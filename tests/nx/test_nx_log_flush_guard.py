"""Guard: ff7.log's stdio is buffered (src/nx/nx_log.c), so the paths that can end the process without the main
thread's sync write the buffers first (the Switch 1 10 s hitch fix, docs/NX_NOTES.md "The 10 s hitch").

- nx_log_redirect_stdio makes stdout and stderr fully buffered (_IOFBF), never line-buffered or unbuffered: either of
  those writes the SD card from the printing thread (tests/nx/test_nx_log_stdio.c checks the behaviour on the host).
- nx_fatal (src/nx/nx_launch.c) calls nx_log_sync_game before show_fatal: the pump does not run under the dialog.
- __libnx_exception_handler (src/nx/nx_initheap.c) calls nx_log_flush_stdio_nowait after its nx.log line.
- Every way out ends play first (nx_log_play(0), S1c Task 27), so that its lines are synced as they come.
- nx_log_flush_stdio_nowait takes no stdio lock it could wait on: its only stdio calls are ftrylockfile, the fflush it
  guards and funlockfile; no fileno (newlib's fileno locks the FILE), fprintf, fputs, fwrite or the like. The fsync
  goes to the fd kept at the redirect (g_ff7_fd).

A text guard: comments are stripped, the function bodies found by brace depth. Run by pytest (tools/nx_check.sh).
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def body(path, name):
    """The body of C function `name` in `path`, comments removed."""
    text = (ROOT / path).read_text()
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    m = re.search(r"\b" + re.escape(name) + r"\s*\([^)]*\)\s*\{", text)
    assert m, f"{path}: no definition of {name}"
    depth, i = 0, m.end() - 1
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return text[i + 1:j]
    raise AssertionError(f"{path}: {name} has no closing brace")


def test_redirect_buffers_both_streams_fully():
    b = body("src/nx/nx_log.c", "nx_log_redirect_stdio")
    modes = re.findall(r"setvbuf\s*\(\s*(stdout|stderr)\s*,[^,]*,\s*(_IO[A-Z]+)", b)
    assert sorted(modes) == [("stderr", "_IOFBF"), ("stdout", "_IOFBF")], modes


def test_nx_fatal_syncs_before_the_dialog():
    b = body("src/nx/nx_launch.c", "nx_fatal")
    s, d = b.find("nx_log_sync_game("), b.find("show_fatal(")
    assert s >= 0 and d >= 0 and s < d, "nx_fatal must call nx_log_sync_game() before show_fatal()"


def test_every_way_out_ends_play_before_its_first_line():
    for path, name in (("src/nx/nx_launch.c", "nx_fatal"), ("src/nx/nx_initheap.c", "__libnx_exception_handler"),
                       ("src/nx/nx_exit.c", "nx_exit_teardown"), ("src/nx/nx_exit.c", "park"),
                       ("src/nx/nx_exit.c", "__wrap_abort"), ("src/nx/nx_main.c", "teardown_begin")):
        b = body(path, name)
        play, line = b.find("nx_log_play(0)"), b.find("nx_logf(")
        assert play >= 0 and (line < 0 or play < line), f"{path}: {name}: nx_log_play(0) before the first line"
    m = body("src/nx/nx_main.c", "main")
    at = m.index("the system asked the program to exit")
    assert "nx_log_play(0)" in m[m.rindex("if (!appletMainLoop())", 0, at):at]
    assert "nx_log_play(0)" in body("src/nx/nx_frames.c", "test_crash_tick")
    assert body("src/nx/nx_log.c", "nx_log_close").lstrip().startswith("nx_log_play(0)")


def test_the_pump_asks_the_log_whether_it_is_play():
    m = body("src/nx/nx_main.c", "main")
    assert re.search(r"nx_log_sync_due\(now, last_sync, freq, window\)", m), "no state of the pump's own: the teardown ends play on another thread"
    assert "g_play" in body("src/nx/nx_log.c", "nx_log_in_play") and "nx_log_in_play()" in body("src/nx/nx_log.c", "nx_log_sync_due")


def test_exception_handler_flushes_without_waiting():
    b = body("src/nx/nx_initheap.c", "__libnx_exception_handler")
    lg, fl = b.find("nx_logf("), b.find("nx_log_flush_stdio_nowait(")
    assert fl >= 0, "the exception handler must call nx_log_flush_stdio_nowait()"
    assert lg < fl, "the nx.log line comes first: the flush may fault again"
    assert "nx_log_sync_game(" not in b, "nx_log_sync_game waits on stdio locks: not from the exception handler"


LOCKING_STDIO = re.compile(r"\b(fileno|fflush|fprintf|printf|vfprintf|fputs|puts|fputc|putc|putchar|fwrite|fseek|ftell|"
                           r"setvbuf|fclose|flockfile|fgetc|fgets|fread|rewind)\s*\(")


def test_nowait_flush_takes_no_lock_it_could_wait_on():
    b = body("src/nx/nx_log.c", "nx_log_flush_stdio_nowait")
    calls = LOCKING_STDIO.findall(b)
    assert calls == ["fflush"], f"locking stdio calls in the no-wait flush: {calls} (only the trylock-guarded fflush)"
    guarded = re.search(r"if\s*\(\s*ftrylockfile\s*\(([^)]*)\)\s*!=\s*0\s*\)\s*continue\s*;\s*fflush\s*\(\1\)", b)
    assert guarded, "the fflush must come right after a failed-ftrylockfile continue, on the same stream"
    assert re.search(r"fsync\s*\(\s*g_ff7_fd\s*\)", b), "fsync the fd kept at the redirect, not fileno(stdout)"
