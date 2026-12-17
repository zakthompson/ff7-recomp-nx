"""Guard: ff7.log's stdio is buffered (src/nx/nx_log.c), so the paths that can end the process without the main
thread's 1 s sync write the buffers first (the Switch 1 10 s hitch fix, docs/NX_NOTES.md "The 10 s hitch").

- nx_log_redirect_stdio makes stdout and stderr fully buffered (_IOFBF), never line-buffered or unbuffered: either of
  those writes the SD card from the printing thread (tests/nx/test_nx_log_stdio.c checks the behaviour on the host).
- nx_fatal (src/nx/nx_launch.c) calls nx_log_sync_game before show_fatal: the pump does not run under the dialog.
- __libnx_exception_handler (src/nx/nx_initheap.c) calls nx_log_flush_stdio_nowait after its nx.log line.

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


def test_exception_handler_flushes_without_waiting():
    b = body("src/nx/nx_initheap.c", "__libnx_exception_handler")
    lg, fl = b.find("nx_logf("), b.find("nx_log_flush_stdio_nowait(")
    assert fl >= 0, "the exception handler must call nx_log_flush_stdio_nowait()"
    assert lg < fl, "the nx.log line comes first: the flush may fault again"
    assert "nx_log_sync_game(" not in b, "nx_log_sync_game waits on stdio locks: not from the exception handler"
