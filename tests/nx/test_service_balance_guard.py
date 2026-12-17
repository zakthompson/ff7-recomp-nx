"""Guard: a libnx service the project opens is closed by the same function (2026-12-17 console crash).

nx_log.c's user_clock() called timeInitialize() with no timeExit(): the refcount ended one above libnx's own, libnx's
__appExit dropped it by one, and the time sessions stayed open in hbloader's process after the NRO returned. On the 4th
start since hbloader last restarted, libnx's __appInit died in timeInitialize (Result 0x4D59, 2345-0038, User Break).
The rule (global constraints): open, use and close an IPC service within one function; nothing is held across __appExit.

This test fails when a *Initialize( call on one of the refcounted services below, in the project's own sources
(src/nx, src/launcher, tests/nx/bringup), has no matching *Exit( in the same function. Table-driven openers
(src/launcher/nx_services.c's k_services, nx_audio_player.cpp's session object) pair open and close by design; for
those the file must still carry the matching *Exit.

Run by pytest (tools/nx_check.sh).
"""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOPS = ("src/nx", "src/launcher", "tests/nx/bringup")
SERVICES = ("time", "clkrst", "pcv", "nifm", "set", "setsys", "psm", "apm", "pl", "hid", "hidsys", "inss", "lbl",
            "audren", "socket")
# open and close live in different functions on purpose; the file must still contain the close
TABLE_DRIVEN = {"src/launcher/nx_services.c", "src/launcher/ui/nx_audio_player.cpp"}
CALL = re.compile(r"\b(" + "|".join(SERVICES) + r")Initialize\(")


def sources():
    out = subprocess.run(["git", "-C", str(ROOT), "ls-files", "--", *TOPS], capture_output=True, text=True,
                         check=True).stdout.split()
    for rel in out:
        if rel.endswith((".c", ".cc", ".cpp")):
            yield rel, (ROOT / rel).read_text()


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def enclosing_function(text, at):
    """The text of the function around `at`: from the last column-0 '{' line before it to the next column-0 '}'."""
    start = text.rfind("\n{", 0, at)
    end = text.find("\n}", at)
    return text[max(start, 0):end if end >= 0 else len(text)]


def test_every_service_open_is_closed_by_the_same_function():
    bad = []
    seen = 0
    for rel, raw in sources():
        text = strip_comments(raw)
        for m in CALL.finditer(text):
            seen += 1
            svc = m.group(1)
            exit_call = re.compile(r"\b" + svc + r"Exit\b")
            scope = text if rel in TABLE_DRIVEN else enclosing_function(text, m.start())
            if not exit_call.search(scope):
                bad.append(f"{rel}: {svc}Initialize( has no {svc}Exit in " +
                           ("the file" if rel in TABLE_DRIVEN else "the same function"))
    assert seen >= 4, "the scan found almost no *Initialize( calls: the pattern or the paths broke"
    assert not bad, "\n".join(bad)
