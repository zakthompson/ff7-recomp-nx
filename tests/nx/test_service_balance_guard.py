"""Guard: a libnx service the project opens is closed by the same function (2026-12-17 console crash).

nx_log.c's user_clock() called timeInitialize() with no timeExit(): the refcount ended one above libnx's own, libnx's
__appExit dropped it by one, and the time sessions stayed open in hbloader's process after the NRO returned. On the 4th
start since hbloader last restarted, libnx's __appInit died in timeInitialize (Result 0x4D59, 2345-0038, User Break).
The rule (global constraints): open, use and close an IPC service within one function; nothing is held across __appExit.

What it checks, in src/nx, src/launcher and tests/nx/bringup (.c/.cc/.cpp, comments and strings blanked, braces parsed
by depth): every `<svc>Initialize` (a call, or a bare function-pointer reference) must be
  - in a function (innermost one, any brace style, methods and lambdas included) that also contains `<svc>Exit`, with
    no `return` between the two unless that return is inside an `if` whose condition names the variable that took the
    Initialize's result (the failure branch); or
  - in a function that does no Exit itself but is named in a table row ({ "x", open_fn, close }) whose row holds
    `<svc>Exit`, or a function whose body does; or
  - a bare reference inside a table row that holds `<svc>Exit` (or such a function) in the same row; or
  - one of PAIRS, an open method whose close is another named method that does the Exit.
Services: the refcounted libnx ones the project could open. Included although libnx's own __appInit owns time, hid,
applet and fs in a plain NRO: the project's own sources never call those, so the scan stays quiet and a new call is caught.

Limits (a text guard, not a compiler): a `return` is only judged inside the first Initialize..Exit stretch of one
function; a goto, longjmp, exception, or a conditional Exit on only some paths is not followed (an Exit under an `if`
counts); an `if` is recognised one level up from the `return`. Macros that hide an Initialize are not seen.

Run by pytest (tools/nx_check.sh).
"""
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOPS = ("src/nx", "src/launcher", "tests/nx/bringup")
SERVICES = ("time", "clkrst", "pcv", "nifm", "set", "setsys", "psm", "apm", "pl", "hid", "hidsys", "inss", "lbl",
            "audren", "audout", "audin", "socket", "nv", "vi", "applet", "ssl", "fs", "ncm", "spl", "bpc", "ns",
            "csrng", "usbHs", "usbComms")
# open and close in different named methods of one object, by design: (file, opening function) -> closing function
PAIRS = {("src/launcher/ui/nx_audio_player.cpp", "open_driver"): "audren_exit",
         # S1c fix round 1: FF7_PERF_APM_ALT holds an apm reference from a raised configuration's set until stock is
         # back on it, and so does FF7_BATTLE_CLOCK (S1c Task 14, through the same apm_hold); every exit path
         # (nx_perf_apm_restore, before exit(), return and svcExitProcess) releases it
         ("src/nx/nx_perf_sys.c", "apm_hold"): "apm_release"}
CONTROL = {"if", "for", "while", "switch", "catch"}
INIT = re.compile(r"\b(" + "|".join(SERVICES) + r")Initialize\b")


def blank(text):
    """Comments and string/char literals replaced by spaces (newlines and length kept, so positions still line up)."""
    out, i, n = [], 0, len(text)
    while i < n:
        c, d = text[i], text[i + 1] if i + 1 < n else ""
        if c == "/" and d == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
        elif c == "/" and d == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
        else:
            out.append(c)
            i += 1
            continue
        out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
        i = j
    return "".join(out)


def match_back(text, close, op="(", cl=")"):
    depth = 0
    for i in range(close, -1, -1):
        if text[i] == cl:
            depth += 1
        elif text[i] == op:
            depth -= 1
            if depth == 0:
                return i
    return -1


def spans_of(text):
    """Every {...} as (kind, name, open, close); kind is func, block (control flow) or other (struct, table row...)."""
    spans, stack = [], []
    for i, c in enumerate(text):
        if c == "{":
            j = i - 1
            while j >= 0 and text[j].isspace():
                j -= 1
            # qualifiers between the ')' and the '{'
            m = re.search(r"\)\s*((?:const|noexcept|override|final|mutable)\s*)*$", text[max(0, j - 80):j + 1])
            kind, name = "other", ""
            if m:
                close = max(0, j - 80) + m.start()
                op = match_back(text, close)
                before = text[:op].rstrip()
                w = re.search(r"([A-Za-z_~][A-Za-z0-9_]*)$", before)
                name = w.group(1) if w else "<lambda>"
                kind = "block" if name in CONTROL else "func"
            elif re.search(r"\b(else|do|try)$", text[max(0, j - 8):j + 1]):
                kind = "block"
            stack.append((kind, name, i))
        elif c == "}" and stack:
            kind, name, o = stack.pop()
            spans.append((kind, name, o, i))
    return spans


def innermost(spans, pos, kinds=None):
    best = None
    for s in spans:
        if s[2] < pos < s[3] and (kinds is None or s[0] in kinds):
            if best is None or s[2] > best[2]:
                best = s
    return best


def exit_in(text, lo, hi, svc):
    return re.search(r"\b" + svc + r"Exit\b", text[lo:hi])


def row_closes(text, spans, row, svc):
    body = text[row[2]:row[3]]
    if re.search(r"\b" + svc + r"Exit\b", body):
        return True
    for ident in set(re.findall(r"[A-Za-z_][A-Za-z0-9_]*", body)):
        for f in spans:
            if f[0] == "func" and f[1] == ident and exit_in(text, f[2], f[3], svc):
                return True
    return False


def failure_branch(text, ret, var):
    """True when `return` at ret sits directly in an `if (...)` whose condition names var (the Initialize's result)."""
    if not var:
        return False
    j = ret - 1
    while j >= 0 and text[j].isspace():
        j -= 1
    if j >= 0 and text[j] == "{":
        j -= 1
        while j >= 0 and text[j].isspace():
            j -= 1
    if j < 0 or text[j] != ")":
        return False
    op = match_back(text, j)
    cond = text[op:j + 1]
    return bool(re.search(r"(?:^|[^A-Za-z0-9_])if\s*$", text[:op]) and re.search(r"\b" + re.escape(var) + r"\b", cond))


def check(rel, raw):
    text = blank(raw)
    spans = spans_of(text)
    bad = []
    for m in INIT.finditer(text):
        svc, pos = m.group(1), m.start()
        line = text.count("\n", 0, pos) + 1
        where = f"{rel}:{line}: {svc}Initialize"
        fn = innermost(spans, pos, ("func",))
        inner = innermost(spans, pos)
        if inner is None or inner[0] == "other":
            # a table row (or other aggregate): the close must be in the same row
            if inner is None or not row_closes(text, spans, inner, svc):
                bad.append(f"{where}: no {svc}Exit (or closing function) in the same table row")
            continue
        if fn is None:
            bad.append(f"{where}: not inside a function or a table row")
            continue
        if exit_in(text, fn[2], fn[3], svc):
            first = re.compile(r"\b" + svc + r"Exit\b").search(text, pos, fn[3])
            stmt = max(text.rfind(c, 0, pos) for c in ";{}")
            v = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*=\s*$", text[stmt + 1:pos])
            var = v.group(1) if v else None
            if first is None:
                bad.append(f"{where}: {svc}Exit comes before it in {fn[1]}")
                continue
            for r in re.finditer(r"\breturn\b", text[pos:first.start()]):
                at = pos + r.start()
                if not failure_branch(text, at, var):
                    bad.append(f"{where}: a return (line {text.count(chr(10), 0, at) + 1}) between it and "
                               f"{svc}Exit in {fn[1]} skips the close")
            continue
        closer = PAIRS.get((rel, fn[1]))
        if closer:
            if not any(f[0] == "func" and f[1] == closer and exit_in(text, f[2], f[3], svc) for f in spans):
                bad.append(f"{where}: its pair {closer} has no {svc}Exit")
            continue
        rows = [s for s in spans if s[0] == "other"
                and re.search(r"[,{]\s*" + re.escape(fn[1]) + r"\s*[,}]", text[s[2]:s[3] + 1])]
        if not rows or not any(row_closes(text, spans, r, svc) for r in rows):
            bad.append(f"{where}: {fn[1]} has no {svc}Exit and no table row pairs it with one")
    return bad


def sources():
    out = subprocess.run(["git", "-C", str(ROOT), "ls-files", "--", *TOPS], capture_output=True, text=True,
                         check=True).stdout.split()
    for rel in out:
        if rel.endswith((".c", ".cc", ".cpp")):
            yield rel, (ROOT / rel).read_text()


def test_every_service_open_is_closed_by_the_same_function():
    bad, seen = [], 0
    for rel, raw in sources():
        seen += len(INIT.findall(blank(raw)))
        bad += check(rel, raw)
    assert seen >= 12, f"the scan found only {seen} *Initialize references: the pattern or the paths broke"
    assert not bad, "\n".join(bad)


# ---- the checker itself, on small sources -------------------------------------------------------------------------

OLD_NX_LOG = """
static uint64_t user_clock(void)
{
    u64 t = 0;
    timeInitialize();   /* counted: harmless if libnx already did it */
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &t))) t = 0;
    return t;
}
"""
FIXED_NX_LOG = """
static uint64_t user_clock(void)
{
    u64 t = 0;
    const Result opened = timeInitialize();
    if (R_SUCCEEDED(opened) && R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &t))) t = 0;
    timeExit();
    return t;
}
"""
SAME_LINE_METHOD = """
class Clock {
  public:
    bool open() { return R_SUCCEEDED(psmInitialize()); }
    void other() {
        psmExit();
    }
};
"""
TABLE_GOOD = """
static Result open_pl(void) { return plInitialize(PlServiceType_User); }
static const service k_services[] = {
    { "setsys", setsysInitialize, setsysExit },
    { "pl", open_pl, plExit },
};
"""
TABLE_NO_CLOSE = """
static Result open_pl(void) { return plInitialize(PlServiceType_User); }
static const service k_services[] = {
    { "setsys", setsysInitialize },
    { "pl", open_pl },
};
void elsewhere(void) { setsysExit(); plExit(); }
"""


def test_checker_fails_on_the_old_nx_log_shape():
    out = check("x.c", OLD_NX_LOG)
    assert len(out) == 1 and "no timeExit" in out[0], out


def test_checker_passes_the_fixed_nx_log_shape():
    assert check("x.c", FIXED_NX_LOG) == []


def test_checker_fails_on_a_same_line_brace_method_with_a_stray_exit_elsewhere():
    out = check("x.cpp", SAME_LINE_METHOD)
    assert len(out) == 1 and "psmInitialize" in out[0], out


def test_checker_fails_on_a_table_with_the_close_entries_removed():
    out = check("x.c", TABLE_NO_CLOSE)
    assert len(out) == 2, out


def test_checker_passes_a_table_with_its_closes():
    assert check("x.c", TABLE_GOOD) == []


def test_checker_fails_on_an_early_return_between_open_and_close():
    src = """
void f(void)
{
    const Result rc = timeInitialize();
    u64 t;
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &t))) return;
    timeExit();
}
"""
    out = check("x.c", src)
    assert len(out) == 1 and "return" in out[0], out


def test_checker_allows_the_failure_branch_return():
    src = """
void f(void)
{
    const Result rc = timeInitialize();
    if (R_FAILED(rc)) { return; }
    timeExit();
}
"""
    assert check("x.c", src) == []
