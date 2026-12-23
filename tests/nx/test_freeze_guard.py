"""Guard for the freeze watcher (src/nx/nx_freeze.c, S1c Task 27): a thread it paused is always resumed, and it is gone before any way
out touches something it reads. tests/nx/test_nx_freeze.c runs it; this reads the text, for what a run on the host cannot show:

- there is one pause and one place that resumes, and between them nothing but the register call and the stack walk (no allocation, no
  text, no lock, no log line: the paused thread may hold any lock);
- each pause comes right after a look at the stop flag, with the thread's handle noted before it;
- every way out calls nx_freeze_stop before its first other step: the teardown, an exit handed over from another thread, exit and abort,
  a fatal message, both ends of the process in nx_main, the exception handler;
- nothing of it runs from an atexit handler, and the end of the process (__wrap__exit) asks for it only when no handler ran before;
- the thread is made in nx_freeze_setup alone, after the question whether FF7_PERF=1 is there.

Comments are stripped, function bodies found by brace depth. Run by pytest."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(path):
    text = re.sub(r"/\*.*?\*/", " ", (ROOT / path).read_text(), flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def body(path, name):
    text = source(path)
    m = re.search(r"\b" + re.escape(name) + r"\s*\([^;{)]*\)\s*\{", text)
    assert m, f"{path}: no definition of {name}"
    depth = 0
    for j in range(m.end() - 1, len(text)):
        depth += {"{": 1, "}": -1}.get(text[j], 0)
        if depth == 0:
            return text[m.end():j]
    raise AssertionError(f"{path}: {name} has no closing brace")


def test_nothing_but_the_registers_and_the_stack_while_paused():
    text = source("src/nx/nx_freeze.c")
    assert text.count("ThreadActivity_Paused") == 1 and text.count("ThreadActivity_Runnable") == 1
    b = body("src/nx/nx_freeze.c", "shoot")
    pause = b.index("svcSetThreadActivity(h, ThreadActivity_Paused)")
    paused = b.index("const Result crc = svcGetThreadContext3(")
    resumed = b.index("resume(h, 0);")
    assert pause < paused < resumed
    between = b[paused:resumed]
    calls = set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", between)) - {"if", "uint8_t"}
    assert calls == {"svcGetThreadContext3", "R_SUCCEEDED", "nx_fz_walk"}, calls
    assert "return" not in between and "goto" not in between, "the resume follows on every path"
    # what stands between the pause and that: the pause's own failure, and only it, leaves
    failed = b[pause:paused]
    assert re.fullmatch(r"svcSetThreadActivity\(h, ThreadActivity_Paused\);\s*if \(R_FAILED\(prc\)\) \{[^{}]*\}\s*", failed), failed
    noted, looked = b.rindex("atomic_store(&g_paused, h);", 0, pause), b.rindex("if (atomic_load(&g_stop))", 0, pause)
    assert noted < looked < pause
    walk = body("src/nx/nx_freeze_rules.h", "nx_fz_walk")
    assert not re.findall(r"\b(?!while|if|uintptr_t|uint64_t)([a-z_]\w*)\s*\(", walk), "the walk calls nothing"


def test_resume_asks_until_it_is_done():
    b = body("src/nx/nx_freeze.c", "resume")
    assert re.search(r"for \(int n = 1;; n\+\+\)", b)
    assert re.findall(r"return", b) == ["return"] * 2, "done, or the thread is gone (or the fault handler's limit)"


def before_all(text, first, *others):
    at = text.find(first)
    assert at >= 0, f"no {first}"
    for o in others:
        k = text.find(o)
        assert k < 0 or at < k, f"{first} must come before {o}"


def test_every_way_out_stops_it_first():
    main, exits = "src/nx/nx_main.c", "src/nx/nx_exit.c"
    before_all(body(main, "teardown_begin"), "nx_freeze_stop(", "nx_rumble_neutral(", "nx_exit_teardown_begin(")
    before_all(body(exits, "nx_exit_teardown"), "nx_freeze_stop(", "nx_logf(", "ff7_teardown(", "nx_gpu_teardown(")
    before_all(body(exits, "park"), "nx_freeze_stop(", "nx_logf(", "nx_thread_reg_mark_parked(", "nx_exit_handoff_post(")
    before_all(body(exits, "__wrap_exit"), "nx_freeze_stop(", "__real_exit(")
    before_all(body(exits, "__wrap_abort"), "nx_freeze_stop(", "nx_logf(", "__real_abort(")
    before_all(body("src/nx/nx_launch.c", "nx_fatal"), "nx_freeze_stop(", "nx_logf(", "show_fatal(")
    before_all(body("src/nx/nx_initheap.c", "__libnx_exception_handler"), "nx_freeze_stop(", "nx_logf(", "nx_log_flush_stdio_nowait(")
    m = body(main, "main")
    for at in [x.start() for x in re.finditer(r"svcExitProcess\(\)", m)]:
        block = m[m.rindex("if (", 0, m.rindex("nx_logf(", 0, at)):at]
        before_all(block, "nx_freeze_stop(", "nx_logf(", "nx_rumble_neutral(", "nx_perf_apm_restore(")
    pending = m[m.index("if (nx_exit_pending(&code))"):]
    before_all(pending, "nx_freeze_stop(", "nx_frames_drain_all(", "nx_refresh_close(", "exit(code)")


def test_nothing_of_it_after_the_atexit_handlers():
    assert "atexit" not in source("src/nx/nx_freeze.c") + source("src/nx/nx_cardtime.c")
    b = body("src/nx/nx_exit.c", "__wrap__exit")
    assert b.count("nx_freeze_stop(") == 1
    assert re.search(r"if \(!d\) \{\s*nx_freeze_stop\([^)]*\);\s*d = decide\(0\);\s*\}", b), \
        "only where no exit handler has taken the decision, that is, where none ran"
    for name in ("decide", "nx_exit_before_release", "nx_exit_decide_at_log_close"):
        assert "nx_freeze" not in body("src/nx/nx_exit.c", name)
    for name in ("nx_log_close",):
        assert "nx_freeze" not in body("src/nx/nx_log.c", name)


def test_the_thread_is_made_only_with_the_setting():
    text = source("src/nx/nx_freeze.c")
    assert text.count("threadClose(") == 1 and "threadClose(" in body("src/nx/nx_freeze.c", "nx_freeze_setup"), \
        "nx_freeze_stop frees nothing: it may run on a thread that crashed inside malloc"
    assert text.count("threadCreate(") == 1 and text.count("nx_cardtime_start(") == 1
    b = body("src/nx/nx_freeze.c", "nx_freeze_setup")
    assert b.lstrip().startswith("if (!ff7r_perf_requested()) return;")
    assert b.index("FF7_FREEZE_WATCH") < b.index("threadCreate(")
    hint = b.index("envIsSyscallHinted(SVC_SET_THREAD_ACTIVITY)")
    assert hint < b.index("threadCreate("), "a call the loader does not permit ends the process: asked for before"
    assert "nx_freeze" not in source("src/launcher/nx_launcher_brls.cpp") + source("src/launcher/nx_services.c")
