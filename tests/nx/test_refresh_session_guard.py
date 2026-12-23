"""src/nx/nx_refresh.c holds a vi session of its own while the display's event is used (S1c Task 37). It is an IPC session, so it must be
closed before __appExit (test_service_balance_guard.py's rule; that scan sees <svc>Initialize only, not smGetService). This checks
the text: nx_main's main closes it on every way out once the game thread runs, nx_refresh.c registers nothing at exit, and it leaves libnx's
own vi session, the game window's, as it is."""
import re
from pathlib import Path

NX = Path(__file__).resolve().parents[2] / "src" / "nx"


def code(name):
    text = re.sub(r"/\*.*?\*/", " ", (NX / name).read_text(), flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_closed_on_every_way_out():
    main = code("nx_main.c")
    main = main[main.index("int main(int argc"):]
    main = main[main.index("while (!atomic_load(&g_game_done))"):]      # the pump: nothing is opened before it
    ways = [m.start() for m in re.finditer(r"\bsvcExitProcess\(\)|\bexit\(code\)|\bnx_fatal\(|\breturn g_game_rc\b", main)]
    assert len(ways) == 6, "a way out was added or left: look at it, then change this number"
    loop_end = main.index("threadWaitForExit(&th)")
    for at in ways:
        # inside the pump each way out is a block of its own; after it the close comes first and holds for both
        start = main.rindex("if (", 0, main.rindex("nx_perf_apm_restore(", 0, at)) if at < loop_end else loop_end
        before = main[start:at]
        assert "nx_refresh_close();" in before, main[max(0, at - 200):at + 20]
    after = main[loop_end:]
    assert after.index("nx_refresh_close();") < after.index("if (!atomic_load(&g_game_started))")


def test_nothing_at_exit_and_libnx_session_left_alone():
    src = code("nx_refresh.c")
    for name in ("atexit", "__attribute__((destructor", "viInitialize", "viExit", "viOpenDefaultDisplay", "viOpenDisplay",
                 "viCloseDisplay", "viGetSession_"):
        assert name not in src, name


def test_event_display_session_in_that_order():
    src = code("nx_refresh.c")
    event = src[src.index("static Result close_event(void)"):]
    event = event[:event.index("}")]
    assert event.index("eventClose(&g_event)") < event.index("close_session(1)")
    assert src.count("eventClose(") == 1 and src.count("close_event()") == 2      # a way that does not signal, and the end
    assert "close_event()" in src[src.index("void nx_refresh_close(void)"):]
    session = src[src.index("static Result close_session("):]
    assert session.index("1020") < session.index("serviceClose(&g_vi)")
