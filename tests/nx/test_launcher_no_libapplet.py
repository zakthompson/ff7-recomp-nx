#!/usr/bin/env python3
"""test_launcher_no_libapplet.py - the launcher shows no library applet (M4b Task 2 rounds 7 and 9, Q-M4b-3 Fix A and B).

Q-M4b-3: Play from the launcher killed the process, intermittently, after the system keyboard (swkbd, a library
applet) had been shown: 7 of 16 Plays against 0 of 8 without one (q-m4b-3-focus-investigation.md). Fix A types text
with an in-app keyboard instead (round 9, M4b-R32: ui/nx_text_keyboard.cpp, from Moonlight-Switch; round 7's D-pad picker
was too clunky); the system keyboard stays only behind FF7NX_L_KBD=system, the
console's control arm. Fix B pumps the queued applet messages in finish(), before nx_main's exit().

Source checks (pytest, tools/nx_check.sh):
  - the launcher's sources name the system keyboard in one place only: nx_launcher_brls.cpp's system_keyboard()
    (getImeManager), called once, in ff7l::host::text_input (every launcher text entry, M4b Task 14) after
    `if (!g_ab.kbd_system) return text_with_keyboard(...)`; text_input is kept through --gc-sections (its link root,
    ff7l_text_input_root, and --require-defined);
    no other launcher source calls swkbd*, libapplet*, appletCreateLibraryApplet, openForText or getImeManager;
  - the in-app keyboard is the default (FF7NX_L_KBD=system the only way to the keyboard), the gate's and the drain's switches
    are there (FF7NX_L_SETTLE_MS default 0 since round 8, FF7NX_L_DRAIN=0);
  - finish() drains before its decision, and the drain calls no exit, svcExitProcess, envSetNextLoad or exit lock;
  - nextload.txt's focus numbers go through nx_exit.c's one existing write.

ELF checks (tools/nx/build_switch2.sh, on the linked game NRO, with its link map beside it):
  python3 -I tests/nx/test_launcher_no_libapplet.py <elf> [<map>]
  - no function from a launcher object (src/launcher/*, libff7_launcher_core.a, libff7_launcher_ui.a) calls swkbdShow, swkbdCreate,
    swkbdInline*, appletCreateLibraryApplet, libappletLaunch, libappletStart, SwitchImeManager::openForText or
    Application::getImeManager, except getImeManager in (anonymous namespace)::system_keyboard();
  - following direct calls (BL and B; linker veneers resolved) from every launcher function but system_keyboard(), no
    path reaches swkbdShow, appletCreateLibraryApplet, libappletLaunch or SwitchImeManager::openForText (virtual calls,
    BLR, are not followed: openForText itself is one, which is why getImeManager is the call that counts);
  - the launcher functions that call appletGetMessage, appletProcessMessage, appletMainLoop or appletGetFocusState are
    in nx_launcher_brls.o only, and none is reached by direct calls from __libnx_exit, __appExit or exit.
Exit 0: all hold; 1: a finding (printed); 2: the ELF, the map or nm could not be read.
"""
import bisect
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BRLS = ROOT / "src/launcher/nx_launcher_brls.cpp"

LIBAPPLET_CALLS = ("swkbdShow", "swkbdCreate", "swkbdInline", "appletCreateLibraryApplet", "libappletLaunch",
                   "libappletStart", "openForText", "getImeManager", "errorApplicationShow", "webPageShow")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def strip_strings(text):
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', text)


def body_of(text, start):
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


def squash(text):
    return " ".join(text.split())


def launcher_sources():
    for p in sorted((ROOT / "src/launcher").rglob("*")):
        if p.suffix in (".c", ".cpp", ".h", ".hpp") and p.is_file():
            yield p


# ---- source checks ----

def test_only_system_keyboard_names_the_ime():
    code = strip_strings(strip_comments(BRLS.read_text()))
    assert code.count("getImeManager") == 1, "getImeManager must be named once, in system_keyboard()"
    sk = squash(body_of(code, code.index("brls::ImeManager* system_keyboard()")))
    assert "brls::Application::getImeManager()" in sk, f"system_keyboard() must hold the getImeManager call: {sk}"
    assert len(re.findall(r"\bsystem_keyboard\(\)", code)) == 2, "system_keyboard() is defined once and called once"
    assert code.count("openForText(") == 1, "openForText is called once, on system_keyboard()'s result"
    assert "system_keyboard()->openForText(" in code


def test_system_keyboard_only_behind_the_switch():
    code = strip_comments(BRLS.read_text())
    head = "void text_input(const std::string& title, const std::string& initial, size_t max_len,"
    lam = squash(body_of(code, code.index(head)))
    gate = "if (!g_ab.kbd_system) return text_with_keyboard(title, initial, max_len, std::move(on_ok));"
    assert lam.startswith(gate), f"text entry must take the in-app keyboard unless FF7NX_L_KBD=system: {lam[:120]}"
    assert "= &ff7l::host::text_input;" in code, "text_input's link root (ff7l_text_input_root) must point at it"
    cm = (ROOT / "src/nx/CMakeLists.txt").read_text()
    assert '"LINKER:--require-defined=ff7l_text_input_root"' in cm, \
        "text_input must stay in the NRO with no caller yet, or the ELF check would not see the keyboard branch"
    assert squash(code).count("return text_with_keyboard(") == 1, "one way to the in-app keyboard: text_input's"
    assert lam.index(gate) < lam.index("system_keyboard()->openForText("), "the keyboard only past the switch"
    assert re.search(r"bool kbd_system = false;", code), "the in-app keyboard must be the default"
    rd = squash(body_of(code, code.index("void read_round7(LauncherAB& ab)")))
    assert 'std::getenv("FF7NX_L_KBD")' in rd and '!std::strcmp(k, "system")) ab.kbd_system = true;' in rd, \
        "FF7NX_L_KBD=system must be the only way to the system keyboard"
    assert 'std::getenv("FF7NX_L_SETTLE_MS")' in rd and 'ab.drain = !env_is("FF7NX_L_DRAIN", "0");' in rd
    assert "constexpr unsigned SETTLE_MS_DEFAULT = 0;" in code, "round 8: the settle wait is off by default"
    assert 'std::getenv("FF7NX_L_FOCUSMODE")' in rd and 'ab.focus_sdl = true;' in rd and 'bool focus_sdl = false;' in code, \
        "round 8: FF7NX_L_FOCUSMODE=sdl is the only way to leave SDL's mode"
    # S1b Task 3 (D1, P18): Switch 1's launcher has no SDL3, so its FF7NX_L_FOCUSMODE=sdl arm logs that and keeps the
    # default; ab.focus_sdl is set only on Switch 2
    from test_exit_path_guard import switch2_arm   # pytest's path (this file also runs as a script, under -I)
    sets = [m.start() for m in re.finditer(r"ab\.focus_sdl = true;", code)]
    assert sets and all(switch2_arm(code, p) == "switch2" for p in sets), "ab.focus_sdl is set on Switch 2 only"
    s1 = [m.start() for m in re.finditer(r'"nx: launcher: FF7NX_L_FOCUSMODE=sdl has no SDL on Switch 1: default"', code)]
    assert len(s1) == 1 and switch2_arm(code, s1[0]) == "switch1", "Switch 1's sdl arm logs that it has no SDL"
    assert code.index("void read_round7(LauncherAB& ab)") < s1[0] < code.index("bool sysbtn_clear_on()"), \
        "the Switch 1 line is read_round7's"
    assert 'env_is("FF7NX_L_SYSBTN_CLEAR", "1")' in code, "log_ab shows the (off by default) borealis clear switch"
    assert "read_round7(ab);" in squash(body_of(code, code.index("LauncherAB read_ab()"))), \
        "round 7's switches must be read with FF7NX_L_ROTATE too"


def test_no_other_launcher_source_shows_a_library_applet():
    bad = []
    for p in launcher_sources():
        if p == BRLS:
            continue
        code = strip_strings(strip_comments(p.read_text(errors="replace")))
        for name in LIBAPPLET_CALLS:
            if re.search(r"\b" + name + r"\w*\s*\(", code):
                bad.append(f"{p.relative_to(ROOT)}: {name}")
    assert not bad, "a launcher source calls a library applet:\n" + "\n".join(bad)
    kb = strip_strings(strip_comments((ROOT / "src/launcher/ui/nx_text_keyboard.cpp").read_text()))
    assert "kb_press(" in kb and "brls::TapGestureRecognizer" in kb, "the in-app keyboard is borealis views over kb_press"
    for banned in ("ImeManager", "openForText", "swkbd", "libapplet"):
        assert banned not in kb, f"the in-app keyboard must not name {banned}"
    assert not (ROOT / "src/launcher/ui/nx_char_picker.cpp").exists(), "round 9 removed the D-pad picker"


def test_play_gate_and_drain():
    code = strip_comments(BRLS.read_text())
    # Play (M4b Task 14): ui/app.cpp's play() asks the host's gate (play_gate_go) before anything, write_and_commit
    # writes the engine files, then the host's commit asks the gate again (fix round 1: the confirm and the write sit
    # between the click and the commit), and only past it aborts curl, runs the fail-safe and chooses Play
    assert squash(body_of(code, code.index("bool play_gate()\n{"))) == "return play_gate_go();"
    commit = squash(body_of(code, code.index("Commit play_commit()\n{")))
    assert commit.startswith("if (!play_gate_go()) return Commit::Wait;"), f"the commit re-asks the gate first: {commit}"
    i_gate2, i_abort, i_safe = (commit.find("if (!play_gate_go()) return Commit::Wait;"),
                                commit.find("ff7l::request_shutdown();"),
                                commit.find("if (play_is_safe()) choose(NX_NEXT_PLAY);"))
    assert -1 < i_gate2 < i_abort < i_safe, f"the commit: gate, then request_shutdown, then the fail-safe: {commit}"
    app = strip_comments((ROOT / "src/launcher/ui/app.cpp").read_text())
    play = squash(body_of(app, app.index("void play(const std::string &quickboot_override) {")))
    i_miss, i_gate, i_write = (play.find("nx_first_missing("), play.find("if (!host::play_gate()) return;"),
                               play.find("write_and_commit(quickboot_override);"))
    assert -1 < i_miss < i_gate < i_write, f"Play: the missing-file check, the settle gate, then the files: {play}"
    wc = squash(body_of(app, app.index("void write_and_commit(const std::string &override_) {")))
    i_files, i_commit = wc.find("Play::write_engine_files("), wc.find("host::play_commit();")
    assert -1 < i_files < i_commit and wc.count("host::play_commit()") == 1, \
        f"the fail-safe and the choice come after the engine files are written: {wc}"
    assert "if (!*ok) {" in wc and wc.index("if (!*ok) {") < i_commit, "a failed write never relaunches"
    # final review I1: the installs the joined worker finished are recorded (enable_new saves profile.xml) on the main
    # thread before the pool's write of the same file starts, not by a sync at the next frame
    i_shut, i_async = wc.find("c.queue->shutdown(); record_installed();"), wc.find("brls::async(")
    assert -1 < i_shut < i_async and wc.count("record_installed();") == 1, \
        f"write_and_commit: record_installed() right after the queue's join, before the engine files' pool job: {wc}"
    assert "request_shutdown(" not in wc, "curl is aborted by the host's commit, past its gate, not before it"
    after = wc[i_commit:]
    assert "if (r == host::Commit::Wait) {" in after and after.index("make_queue();") < after.index("restore();"), \
        f"a wait at the commit lets the downloads carry on: {after}"
    assert len(re.findall(r"\bhost::play_commit\(", squash(app))) == 1, "one way to Play"
    gate = squash(body_of(code, code.index("nx_settle play_settle_now(unsigned* left)")))
    assert "nx_play_settle(" in gate and "g_swkbd_open ? 1 : 0, g_ab.settle_ms, left)" in gate
    fin = squash(body_of(code, code.index("nx_next finish(const LauncherAB& ab, nx_next next)")))
    order = [fin.find(s) for s in ("nx_launcher_heap_leases(", "settle_before_exit(ab);", "g_exit_requested.load()",
                                   "nx_failsafe_action(NX_FS_AFTER_TEARDOWN")]
    assert -1 not in order and order == sorted(order), f"finish() must drain before its decision: {fin}"
    drain = squash(strip_strings(body_of(code, code.index("void settle_before_exit(const LauncherAB& ab)"))))
    for call in ("if (pump) {", "ab.drain && g_borealis_exited", "appletGetMessage(&m)", "appletProcessMessage(m)", "svcSleepThread(",
                 "g_exit_requested.store(true);", "nx_exit_set_nextload_note("):
        assert call in drain, f"settle_before_exit lacks {call}"
    for bad in ("exit(", "svcExitProcess", "envSetNextLoad", "appletUnlockExit", "appletLockExit", "nx_exit_request_next"):
        assert bad not in drain, f"the drain must not call {bad}"
    unhook = squash(body_of(code, code.index("void unhook_exit_request()")))
    assert "appletUnhook(&g_focus_hook);" in unhook, "the focus hook leaves libnx's list with the exit hook"
    hook = squash(body_of(code, code.index("void on_focus_hook(AppletHookType hook, void*)")))
    assert "record_focus((int)appletGetFocusState());" in hook and "g_focus_change_tick = armGetSystemTick();" in hook, hook
    for bad in ("nx_logf", "exit(", "appletGetMessage", "appletSetFocusHandlingMode"):
        assert bad not in hook, f"the hook only counts and records: {bad}"
    rec = squash(strip_strings(body_of(code, code.index("void record_focus(int st)"))))
    assert "nx_logf" not in rec, "the hook only records; the main loop logs"


def test_nextload_note_rides_the_existing_write():
    ex = strip_comments((ROOT / "src/nx/nx_exit.c").read_text())
    assert ex.count("fopen(NX_NEXTLOAD_PATH") == 1, "nextload.txt has one write"
    snl = squash(body_of(ex, ex.index("static void set_next_load(nx_next t)")))
    assert "nx_nextload_format_note(file, sizeof file," in snl and "g_note_set ? &g_note : NULL" in snl
    setter = squash(body_of(ex, ex.index("void nx_exit_set_nextload_note(unsigned la, uint64_t focus_ms, unsigned msgs, const char *fm)")))
    assert setter == ('g_note.la = la; g_note.focus_ms = focus_ms; g_note.msgs = msgs; '
                      'snprintf(g_note.fm, sizeof g_note.fm, "%s", fm ? fm : ""); g_note_set = 1;'), setter


# ---- ELF checks ----

FORBIDDEN = re.compile(r"^(swkbdShow|swkbdCreate|swkbdInline\w*|appletCreateLibraryApplet|libappletLaunch|libappletStart"
                       r"|_ZN4brls16SwitchImeManager11openForText\w*|_ZN4brls11Application13getImeManagerEv)$")
REACH_FORBIDDEN = re.compile(r"^(swkbdShow|appletCreateLibraryApplet|libappletLaunch"
                             r"|_ZN4brls16SwitchImeManager11openForText\w*)$")
# (anonymous namespace)::system_keyboard(); GCC marks the internal-linkage name with L (_ZN12_GLOBAL__N_1L15...)
ALLOWED_CALLERS = ("_ZN12_GLOBAL__N_115system_keyboardEv", "_ZN12_GLOBAL__N_1L15system_keyboardEv")
ALLOWED_CALLEE = "_ZN4brls11Application13getImeManagerEv"
APPLET_PUMP = re.compile(r"^(appletGetMessage|appletProcessMessage|appletMainLoop|appletGetFocusState)$")
EXIT_ROOTS = ("__libnx_exit", "__appExit", "exit", "__wrap_exit", "_exit", "__wrap__exit")
# The atexit handlers are reached through function pointers, which the walk does not follow: they are roots of their own
# (round 8, review minor 6). A name missing from the ELF (inlined, or not in this build) is skipped.
ATEXIT_ROOTS = ("release_at_exit", "heap_restore_at_exit", "nx_log_close", "ff7_audio_out_close",
                "nx_exit_before_release", "nx_exit_decide_at_log_close")
STOP = re.compile(r"(^_Unwind_|^__cxa_(throw|rethrow|bad_|pure_virtual|deleted_virtual|call_unexpected)"
                  r"|^_ZSt\d+__throw_|^_ZSt9terminatev$|^_ZN10__cxxabiv1|^__assert_func$|^__stack_chk_fail$)")
LAUNCHER_OBJ = re.compile(r"(/src/launcher/|libff7_launcher_core\.a\(|libff7_launcher_ui\.a\()")


def die(msg):
    print(f"test_launcher_no_libapplet: {msg}")
    sys.exit(2)


def load_segments(path):
    with open(path, "rb") as f:
        head = f.read(64)
        if head[:4] != b"\x7fELF" or head[4] != 2 or head[5] != 1:
            die(f"{path}: not a little-endian ELF64")
        e_phoff = struct.unpack_from("<Q", head, 0x20)[0]
        e_phentsize, e_phnum = struct.unpack_from("<HH", head, 0x36)
        loads = []
        for i in range(e_phnum):
            f.seek(e_phoff + i * e_phentsize)
            p_type, _flags, p_offset, p_vaddr, _paddr, p_filesz = struct.unpack("<IIQQQQ", f.read(40))
            if p_type == 1:
                loads.append((p_vaddr, p_offset, p_filesz))
    return loads


def launcher_ranges(map_path):
    """[(addr, size, object)] of the .text input sections from launcher objects, from the link map."""
    out, pending = [], None
    sec = re.compile(r"^ (\.text\S*)\s*$")
    full = re.compile(r"^ (\.text\S*)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
    in_map = False
    with open(map_path, errors="replace") as f:
        for line in f:
            if not in_map:
                in_map = line.startswith("Linker script and memory map")
                continue
            m = sec.match(line)
            if m:
                pending = m.group(1)
                continue
            m = full.match(line)
            if m and (m.group(1) or pending):
                addr, size, obj = int(m.group(2), 16), int(m.group(3), 16), m.group(4).strip()
                if size and addr and LAUNCHER_OBJ.search(obj):
                    out.append((addr, size, obj))
            pending = None
    return out


def check_elf(elf, map_path):
    nm = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64/bin/aarch64-none-elf-nm")
    if not os.path.isfile(elf):
        die(f"no ELF at {elf}")
    if not os.path.isfile(map_path):
        die(f"no link map at {map_path}")
    try:
        out = subprocess.run([nm, "-S", "--defined-only", elf], check=True, capture_output=True, text=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        die(f"{nm} failed: {e}")
    funcs, by_name = {}, {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) != 4 or parts[2] not in "tTwW":
            continue
        start, size, name = int(parts[0], 16), int(parts[1], 16), parts[3]
        if size and (start not in funcs or funcs[start][1].startswith("$")):
            funcs[start] = (size, name)
        by_name.setdefault(name, start)
    starts = sorted(funcs)
    loads = load_segments(elf)
    fh = open(elf, "rb")

    def holder(addr):
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and addr < starts[i] + funcs[starts[i]][0]:
            return starts[i]
        return None

    def read(vaddr, size):
        for base, off, filesz in loads:
            if base <= vaddr and vaddr + size <= base + filesz:
                fh.seek(off + vaddr - base)
                return fh.read(size)
        return None

    callee_cache = {}

    def callees(fn):
        if fn in callee_cache:
            return callee_cache[fn]
        size = funcs[fn][0]
        code = read(fn, size & ~3) or b""
        res = []
        for k, (insn,) in enumerate(struct.iter_unpack("<I", code)):
            if insn & 0xFC000000 not in (0x94000000, 0x14000000):   # BL, B
                continue
            imm = insn & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            target = fn + 4 * k + 4 * imm
            if fn <= target < fn + size:
                continue
            h = holder(target)
            if h is None:
                continue
            m = re.match(r"^__(.+)_veneer$", funcs[h][1])
            if m and m.group(1) in by_name and by_name[m.group(1)] in funcs:
                h = by_name[m.group(1)]
            res.append(h)
        callee_cache[fn] = res
        return res

    ranges = launcher_ranges(map_path)
    if not ranges:
        die(f"{map_path}: no .text section from a launcher object (src/launcher, libff7_launcher_core.a, "
            "libff7_launcher_ui.a)")
    launcher = {}   # function start -> object
    for addr, size, obj in ranges:
        i = bisect.bisect_left(starts, addr)
        while i < len(starts) and starts[i] < addr + size:
            launcher[starts[i]] = obj
            i += 1
    fails = []

    # 1. direct calls from launcher functions
    allowed_seen = 0
    for fn in sorted(launcher):
        name = funcs[fn][1]
        for c in callees(fn):
            cname = funcs[c][1]
            if not FORBIDDEN.match(cname):
                continue
            if name in ALLOWED_CALLERS and cname == ALLOWED_CALLEE:
                allowed_seen += 1
                continue
            fails.append(f"{name} ({os.path.basename(launcher[fn])}) calls {cname}")
    if not allowed_seen:
        fails.append(f"{ALLOWED_CALLERS[0]} (the FF7NX_L_KBD=system branch) was not found calling {ALLOWED_CALLEE}: "
                     "the check would not see the keyboard")

    # 2. what launcher functions reach by direct calls (system_keyboard() left out)
    parent = {}
    queue = []
    for fn in launcher:
        if funcs[fn][1] not in ALLOWED_CALLERS:
            parent[fn] = None
            queue.append(fn)
    reached_bad = []
    while queue:
        fn = queue.pop()
        name = funcs[fn][1]
        if REACH_FORBIDDEN.match(name):
            reached_bad.append(fn)
            continue
        if STOP.search(name) or name in ALLOWED_CALLERS:
            continue
        for c in callees(fn):
            if c not in parent:
                parent[c] = fn
                queue.append(c)
    for fn in reached_bad:
        chain = []
        while fn is not None:
            chain.append(funcs[fn][1])
            fn = parent[fn]
        fails.append("a launcher function reaches a library applet by direct calls: " + " <- ".join(chain))

    # 3. the applet pump's callers in the launcher: nx_launcher_brls.o only, and not reached from the exit path
    pumpers = {fn for fn in launcher if any(APPLET_PUMP.match(funcs[c][1]) for c in callees(fn))}
    for fn in sorted(pumpers):
        if not launcher[fn].endswith("nx_launcher_brls.o"):
            fails.append(f"{funcs[fn][1]} ({os.path.basename(launcher[fn])}) pumps the applet outside nx_launcher_brls.o")
    seen, queue = set(), [by_name[n] for n in EXIT_ROOTS + ATEXIT_ROOTS if n in by_name and by_name[n] in funcs]
    roots = len(queue)
    # round 8 fix round 1: every exit root and every atexit root must resolve in the ELF, or the walk silently covers less
    for n in EXIT_ROOTS + ATEXIT_ROOTS:
        if not (n in by_name and by_name[n] in funcs):
            fails.append(f"exit root {n} does not resolve to a function in the ELF: the walk would not start from it")
    while queue:
        fn = queue.pop()
        if fn in seen:
            continue
        seen.add(fn)
        if STOP.search(funcs[fn][1]):
            continue
        queue.extend(callees(fn))
    for fn in sorted(pumpers & seen):
        fails.append(f"{funcs[fn][1]} pumps the applet and is reached from the exit path ({', '.join(EXIT_ROOTS + ATEXIT_ROOTS)})")

    if fails:
        for f in fails:
            print("test_launcher_no_libapplet: FAIL: " + f)
        return 1
    print(f"test_launcher_no_libapplet: {len(launcher)} launcher functions: no library applet call (getImeManager only "
          f"in system_keyboard(), FF7NX_L_KBD=system), none reached by direct calls; applet pump in "
          f"{', '.join(sorted(funcs[f][1] for f in pumpers)) or 'none'} (nx_launcher_brls.o), not reached from "
          f"{roots} exit root(s) ({len(seen)} functions walked)")
    return 0


if __name__ == "__main__":
    args = sys.argv[1:]
    if not args or len(args) > 2:
        print("usage: test_launcher_no_libapplet.py <elf> [<map>]", file=sys.stderr)
        sys.exit(2)
    elf = args[0]
    sys.exit(check_elf(elf, args[1] if len(args) == 2 else os.path.splitext(elf)[0] + ".map"))
