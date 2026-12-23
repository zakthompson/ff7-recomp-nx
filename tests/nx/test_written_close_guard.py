"""Guard: a file that was opened for writing is closed through ff7_fclose_written (src/host/ff7_fclose.h), which flushes it
first (S1c Task 27): newlib's fclose writes what is left while it holds the lock of its list of open files, and a slow card
then holds up every fopen and fclose of the game. In the code that runs in the game, each fopen with a write mode must be
followed by such a close before any plain fclose. pcrecomp's and FFNx's closes of a file that may have been written are named
one by one. (nx_startup.c, nx_exit.c and nx_log.c flush themselves before their fsync.)

A text guard: comments are stripped, the next close after the open is the one that is looked at. Run by pytest."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOPS = ("src/host", "src/mods", "src/ffnx_port", "src/hle")
OPEN = re.compile(r"\bfopen\s*\((?:[^;]*?),\s*\"[wa][^\"]*\"\s*\)")
CLOSE = re.compile(r"\b(ff7_fclose_written|fclose)\s*\(")
# the Mac's tools; a fatal line, flushed and synced already
NOT_IN_PLAY = {"src/ffnx_port/patch_recomp.cpp", "src/ffnx_port/ffnx_guest_static.cpp"}


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def bad_closes(text):
    text = strip_comments(text)
    out = []
    for m in OPEN.finditer(text):
        c = CLOSE.search(text, m.end())
        if c and c.group(1) == "fclose":
            out.append(text.count("\n", 0, m.start()) + 1)
    return out


def test_written_files_are_flushed_before_the_close():
    bad, seen = [], 0
    for top in TOPS:
        for p in sorted((ROOT / top).rglob("*")):
            rel = str(p.relative_to(ROOT))
            if p.suffix not in (".c", ".cpp") or rel in NOT_IN_PLAY:
                continue
            text = p.read_text(errors="replace")
            seen += len(OPEN.findall(strip_comments(text)))
            bad += [f"{rel}:{line}" for line in bad_closes(text)]
    assert seen >= 9, f"only {seen} opens for writing found: the pattern broke"
    assert not bad, "closed without the flush: " + ", ".join(bad)


def test_the_handles_of_the_game_and_of_ffnx():
    assert "ff7_fclose_written(g_fh[i])" in (ROOT / "src/ffnx_port/win32_compat.cpp").read_text(), "CloseHandle"
    ffnx = (ROOT / "patches/ffnx/nx-0037-log-and-closes-off-the-card.patch").read_text()
    assert ffnx.count("+") and ffnx.count("ff7_fclose_written(") == 3, "FFNx: close_file, the save states' close, ff7sound.cfg"
    pcr = (ROOT / "patches/pcrecomp/nx-0014-written-files-flushed-before-close.patch").read_text()
    assert "+    if (!g_fro[i]) fflush(g_files[i]);\n+    fclose(g_files[i]);" in pcr
    assert pcr.count("slot_close(") >= 4 and "fflush(f); fclose(f);" in pcr


def test_the_guard_itself():
    good = 'FILE *f = fopen(p, "wb");\n fwrite(a, 1, n, f);\n ok = ff7_fclose_written(f) == 0;'
    assert bad_closes(good) == []
    assert bad_closes(good.replace("ff7_fclose_written", "fclose")) == [1]
    assert bad_closes('f = std::fopen(p.c_str(), "ab"); std::fclose(f);') == [1]
    assert bad_closes('f = fopen(p, "rb"); fclose(f);') == []
