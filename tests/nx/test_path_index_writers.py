"""Guard for the path index's writers (S1c Task 3, Review Focus 1).

The path index (src/hle/ff7_path_index.c) answers "missing" from memory. A file made under its roots (the game folder;
the mod cache from Task 5) by a writer that does not tell it (ff7_pathindex_note) stays "missing" for the rest of the
run: a stale negative, and FFNx's fopen/stat/access then fail for a file that is there. So every write-capable call
in the game's code is either a writer that notifies, or is outside the roots, or does not run on the Switch, and this
test pins the list. A new write call fails it with its location; put it in ALLOWED with the reason, after making it
notify when it writes under the roots.

Scanned: src/ (the launcher's folder apart: see LAUNCHER), external/FFNx/src (FF7: files and folders named ff8 are
skipped) and pcrecomp's win32hle (the game's own Win32 file calls; its *_selftest.c skipped). A hit is one of:
  - std::ofstream / std::fstream;
  - std::filesystem::create_directory, create_directories, remove, remove_all, rename, copy, copy_file, resize_file;
  - a raw _mkdir, mkdir, rename, remove, unlink, _unlink, rmdir, _rmdir or creat call (std:: or :: or none; a member
    call, a declaration and std::remove's 3-argument algorithm are not);
  - open(..., O_CREAT | O_WRONLY | O_RDWR ...);
  - ff7_rename_replace / ff7_replace_keep_bak (src/host/ff7_rename.h: renames);
  - fopen with a mode that writes ("w", "a" or "+"), or with a mode that is not a literal, except in FFNx's macro'd
    units, where fopen is ffnx_fopen (src/ffnx_port/include/ffnx_prelude.h), which notifies: external/FFNx/src and
    src/ffnx_port/*.cpp, up to an "#undef fopen" ("(fopen)(", "::fopen" and "std::fopen" are never macro'd).
Comments and string literals do not count. Each hit is named "<file>:<function>" (the definition around it); ALLOWED
holds each name's hit count, so a new write call inside a listed function fails too.

Run by pytest (tools/nx_check.sh). `python3 -I tests/nx/test_path_index_writers.py` prints the hits.
"""
import os
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# The launcher is its own run of the NRO: nx_main.c's launcher mode exits, and Play starts the game mode as the
# loader's next load (src/nx/nx_exit.c), so nothing it writes can be written while a game's index exists. The game's
# sources do not call it (test_no_launcher_calls_in_game below).
LAUNCHER = "src/launcher/"

NOTIFIES = "notifies (ff7_pathindex_note after the write)"
NOTIFIES_HLE = "notifies (pcrecomp nx-0013: hle_path_changed after the write; ff7_files.c notes it)"
OUTSIDE = "outside the roots"
OFF_NX = "off on NX"
ALLOWED = {
    # ---- notifies
    "src/ffnx_port/win32_compat.cpp:MoveFileExA": (2, NOTIFIES + ": REMOVED from, the target as what moved"),
    "src/ffnx_port/win32_compat.cpp:ffnx_fopen": (1, NOTIFIES + ": (fopen) in a write mode: CREATED_FILE"),
    "src/ffnx_port/win32_compat.cpp:DeleteFileA": (1, NOTIFIES + ": REMOVED"),
    "src/ffnx_port/win32_compat.cpp:CreateDirectoryA": (1, NOTIFIES + ": CREATED_DIR"),
    "src/ffnx_port/win32_compat.cpp:ffnx_mkdir": (1, NOTIFIES + ": CREATED_DIR (FFNx's _mkdir, windows.h)"),
    "src/hle/ff7_kernel32.c:k_CreateDirectoryA": (1, NOTIFIES + ": CREATED_DIR"),
    "src/hle/ff7_kernel32.c:k_DeleteFileA": (1, NOTIFIES + ": REMOVED"),
    "src/hle/ff7_kernel32.c:k_MoveFileA": (1, NOTIFIES + ": REMOVED from, the target as what moved"),
    "src/mods/mods.cpp:extract_entry": (6, NOTIFIES + ": the .part renamed into place (the mod cache, a root from Task "
                                            "5), before the redirect hands the path out; a failed rename: CHANGED. "
                                            "materialize's first use and ff7_mods_prepare (Task 6) both write through it"),
    "src/mods/mods.cpp:mkdirs": (2, NOTIFIES + ": CREATED_DIR per folder made (the mod cache)"),
    "src/mods/mods.cpp:evict_cache": (2, NOTIFIES + ": REMOVED per file the size limit deletes (the mod cache), and "
                                         "for its mod folder's .ff7r-prepared once"),
    "src/mods/mods.cpp:write_stamp": (2, NOTIFIES + ": CREATED_FILE for a cache folder's .ff7r-stamp, and for "
                                         "ff7_mods_prepare's .ff7r-prepared, once written; a failed write removed: "
                                         "CHANGED"),
    "src/mods/mods.cpp:write_sizes": (5, NOTIFIES + ": a cache folder's .ff7r-sizes (S1c Task 17) written as .part, "
                                         "then renamed: noted as moved once there; a failed rename: CHANGED (the old "
                                         "file may be gone)"),
    "src/mods/mods.cpp:forget_cleared": (1, NOTIFIES + ": REMOVED the launcher's list of cleared folders (the mod cache)"),
    "src/mods/mods.cpp:move_aside": (1, NOTIFIES + ": REMOVED the cache folder, CREATED_DIR where it waits to be deleted"),
    "src/mods/mods.cpp:remove_tree": (4, NOTIFIES + ": REMOVED per file and folder removed (two platform variants): "
                                         "prune_cache's folders, and ff7_mods_prepare's emptied stale folder"),
    "src/mods/mods.cpp:copy_save": (3, NOTIFIES + ": a save copied to game/save or save-trash: as .part, then renamed: "
                                       "CREATED_FILE; a failed one's .part is removed, which nothing asks for"),
    "src/mods/mods.cpp:move_save": (2, NOTIFIES + ": a save moved: noted as moved; copied instead: REMOVED the source"),
    "src/mods/mods.cpp:keep_save": (1, NOTIFIES + ": REMOVED a mod's save whose bytes are in save-trash already"),
    "src/mods/mods.cpp:rescue_save": (1, NOTIFIES + ": REMOVED a copy whose bytes are the archive's own, or in game/save already"),
    # ---- the game's own CreateFileA (pcrecomp nx-0013)
    "external/pcrecomp/runtime/win32hle/kernel32_ext.c:k_CreateFileA": (2, NOTIFIES_HLE + ": every write-mode stream "
        "it opens (the game's saves, save/saveNN.ff7, are made here), and OPEN_ALWAYS's wb+ create"),
    "external/pcrecomp/runtime/win32hle/kernel32_ext.c:k_WritePrivateProfileStringA": (1, NOTIFIES_HLE + ": after its "
        "append and fclose (FF7 writes no profile file)"),
    "external/pcrecomp/runtime/win32hle/kernel32_ext.c:hle_file_reopen": (1, "a save state's reopen of a file that "
                                                                            "was open when saved: rb+ or rb, no create"),
    # ---- outside the roots (the game folder, the mod cache): <files> is the game folder's parent
    "src/host/ff7_savestate.c:ss_paths": (2, OUTSIDE + ": <files>/savestates or FF7_SAVESTATE_DIR (its fallback, "
                                              "./savestates, is read by the host's own fopen, never through the index)"),
    "src/host/ff7_savestate.c:save_current": (1, OUTSIDE + ": savestates/current.txt"),
    "src/host/ff7_savestate.c:slots_init": (1, OUTSIDE + ": savestates/quick.ff7s -> slot01.ff7s"),
    "src/host/ff7_savestate.c:write_file": (4, OUTSIDE + ": savestates/<slot>.ff7s, its .tmp and .bak"),
    "src/host/ff7_savestate.c:poll_cmd_file": (1, OUTSIDE + ": the runner's command file beside the states"),
    "src/host/ff7_savestate.c:ff7_savestate_test_point": (1, OUTSIDE + ": the test's checksum file, beside the states"),
    "src/host/ff7_hext.cpp:write_status": (2, OUTSIDE + ": <files>/mods/hext_status.txt"),
    "src/host/ff7_rename.h:ff7_rename_replace": (1, "a helper: its callers are hits of their own"),
    "src/host/ff7_rename.h:ff7_replace_keep_bak": (3, "a helper: its callers are hits of their own"),
    "src/mods/mods.cpp:AnimCache::save": (6, OUTSIDE + ": <files>/modanims.bin"),
    "src/mods/mods.cpp:fix_lastmap_scripts": (5, OUTSIDE + ": <files>/modfix/"),
    "src/nx/nx_log.c:nx_log_close": (1, OUTSIDE + ": logs/running"),
    "src/nx/nx_log.c:keep_long_log": (5, OUTSIDE + ": logs/nx.log -> nx.prev.log, the one before by way of nx.prev2.log"),
    "src/nx/nx_log.c:nx_log_init": (8, OUTSIDE + ": the card's ff7-recomp-nx/{,config,mods,logs} folders, logs/nx.log, an old "
                                        "logs/trail.txt -> trail.abort.txt, logs/running"),
    "src/nx/nx_log.c:nx_log_redirect_stdio": (3, OUTSIDE + ": logs/ff7.log -> ff7.prev.log, a line added to logs/running"),
    "src/nx/nx_boot_stage.c:nx_boot_stage": (1, OUTSIDE + ": logs/boot_stage.txt"),
    "src/nx/nx_boot_stage.c:nx_boot_trail_log": (1, OUTSIDE + ": logs/boot_stage.txt"),
    "src/nx/nx_startup.c:write_crash_report": (1, OUTSIDE + ": logs/crash.txt"),
    "src/nx/nx_startup.c:copy_file": (2, OUTSIDE + ": logs/ff7.crash.log, ff7.closed.log, trail.crash.txt, trail.closed.txt"),
    "src/nx/nx_startup.c:report_previous_crash": (1, OUTSIDE + ": logs/trail.txt, once kept"),
    "src/host/ff7_trail.c:ff7_trail_write": (1, OUTSIDE + ": logs/trail.txt (off the Switch FF7_TRAIL_PATH, or the working "
                                                 "folder: a file no part of the game asks for)"),
    "src/host/ff7_trail.c:ff7_trail_finish": (1, OUTSIDE + ": the same file, removed at the teardown"),
    "src/nx/nx_main.c:test_crash_check": (1, OUTSIDE + ": config/test_crash_once.txt"),
    "src/nx/nx_main.c:consume_nextload": (1, OUTSIDE + ": logs/nextload.txt"),
    "src/nx/nx_main.c:main": (1, "game/save made before the game thread starts: before the index exists (made in "
                                 "ff7_boot.c after the chdir, it lists on first use)"),
    "src/nx/nx_exit.c:set_next_load": (2, OUTSIDE + ": logs/nextload.txt"),
    "src/ffnx_port/ffnx_guest_static.cpp:static_fatal": (3, OUTSIDE + ": logs/nx.log, before main (no index yet)"),
    "src/ffnx_port/pipeline_cache.cpp:ff7r_pcache_write": (3, OUTSIDE + ": <files>/pipelinecache"),
    "src/ffnx_port/pipeline_cache.cpp:remove_tree": (2, OUTSIDE + ": <files>/pipelinecache"),
    "src/ffnx_port/pipeline_cache.cpp:setup": (2, OUTSIDE + ": <files>/pipelinecache"),
    "src/ffnx_port/achievements.cpp:ff7_achievements_frame": (1, OUTSIDE + ": <files>/achievements"),
    "src/ffnx_port/steam_android.cpp:load": (1, OUTSIDE + ": <files>/steam"),
    "src/ffnx_port/include/windows.h:fopen_s": (1, "not macro'd (windows.h comes before ffnx_prelude.h's fopen), but "
                                                   "nothing in FFNx's FF7 sources calls it"),
    # ---- off on NX
    "external/FFNx/src/saveload.cpp:make_path": (1, OFF_NX + ": texture dumps (save_textures); its _mkdir is "
                                                     "ffnx_mkdir, which notifies anyway"),
    "external/FFNx/src/lighting.cpp:Lighting::save": (1, OFF_NX + ": the lighting dev tools' config (enable_devtools)"),
    "external/FFNx/src/common.cpp:common_create_window": (1, OFF_NX + ": steam_appid.txt (enable_steam_achievements; "
                                                              "the launcher sets it false)"),
    "external/FFNx/src/redirect.cpp:attempt_redirection": (1, OFF_NX + ": the Steam 2013 edition's cache folder "
                                                               "(steam_edition); the port is detected as the Windows "
                                                               "Store edition"),
}

SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl"}
TREES = (("src", "src"), ("external/FFNx/src", "external/FFNx/src"),
         ("external/pcrecomp/runtime/win32hle", "external/pcrecomp/runtime/win32hle"))

RAW_CALL = re.compile(r"(?<![\w.>])(?:std\s*::\s*|::\s*)?(_mkdir|mkdir|rename|remove|unlink|_unlink|rmdir|_rmdir|creat)"
                      r"\s*\(")
FS_CALL = re.compile(r"\bstd\s*::\s*filesystem\s*::\s*(create_directory|create_directories|remove_all|remove|rename|"
                     r"copy_file|copy|resize_file)\s*\(")
STREAM = re.compile(r"\bstd\s*::\s*(ofstream|fstream)\b")
OPEN_CREATE = re.compile(r"(?<![\w.>])(?:::\s*)?open\s*\(")
RENAME_HELPER = re.compile(r"\b(ff7_rename_replace|ff7_replace_keep_bak)\s*\(")
FOPEN = re.compile(r"(\(\s*fopen\s*\)|(?<![\w.>])(?:std\s*::\s*|::\s*)?fopen)\s*\(")
DECL_BEFORE = re.compile(r"(?:\b(?:void|bool|int|static|inline|auto|char|const|extern|unsigned|long|BOOL|DWORD)\b"
                         r"\s*[\*&]?\s*)$")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "do", "else", "case", "__declspec",
            "__attribute__", "defined", "alignas", "decltype", "static_assert", "_Static_assert"}


def strip(text):
    """(code, code_s): comments as blanks; in code the string and char literals' insides blanked too, in code_s kept.
    Newlines and offsets are kept, so a position is the same in both and in the file."""
    code, code_s = list(text), list(text)
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                code[k] = code_s[k] = " "
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if text[k] != "\n":
                    code[k] = code_s[k] = " "
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            for k in range(i + 1, min(j, n)):
                code[k] = " "
            i = j + 1
        else:
            i += 1
    return "".join(code), "".join(code_s)


def call_args(code_s, open_paren):
    """the top-level arguments of the call whose '(' is at open_paren (texts), or None"""
    depth, start, args, i = 0, open_paren + 1, [], open_paren
    in_str = None
    while i < len(code_s):
        c = code_s[i]
        if in_str:
            if c == "\\":
                i += 2
                continue
            if c == in_str:
                in_str = None
        elif c in "\"'":
            in_str = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append(code_s[start:i].strip())
                return args
        elif c == "," and depth == 1:
            args.append(code_s[start:i].strip())
            start = i + 1
        i += 1
    return None


DEF_NAME = re.compile(r"((?:[A-Za-z_]\w*\s*::\s*)*~?[A-Za-z_]\w*)\s*\(")
CONTAINER = re.compile(r"^(?:template\s*<.*>\s*)?(?:namespace\b|extern\s*\"\s*\"|(?:struct|class|union|enum)\b(?:\s+class)?"
                       r"\s*(\w*))", re.S)


def branch_views(code):
    """(view_a, view_b, keep_a, keep_b): code with its preprocessor lines blanked, and in view_a every #if's first
    branch kept (the others blanked), in view_b every #if's last branch; keep_*[line] says whether a line is in it.
    So "#ifdef X ... f(a) { ... #else ... f(b) { ... #endif" keeps its braces balanced in each view, and a function
    defined twice for two platforms is found in one view or the other."""
    lines = code.split("\n")
    conds, path, where, cont = [], [], [], False   # conds: branch counts; path: (cond, branch) of the open ones
    directive = []
    for line in lines:
        st = line.lstrip()
        is_dir = cont or st.startswith("#")
        word = re.match(r"#\s*(\w+)", st).group(1) if st.startswith("#") and re.match(r"#\s*(\w+)", st) else ""
        if not cont and word in ("if", "ifdef", "ifndef"):
            conds.append(1)
            path.append([len(conds) - 1, 0])
        elif not cont and word in ("else", "elif", "elifdef", "elifndef") and path:
            path[-1][1] += 1
            conds[path[-1][0]] += 1
        elif not cont and word == "endif" and path:
            path.pop()
        where.append([tuple(x) for x in path])
        directive.append(is_dir)
        cont = is_dir and line.rstrip().endswith("\\")
    keep_a = [not d and all(b == 0 for _, b in w) for d, w in zip(directive, where)]
    keep_b = [not d and all(b == conds[c] - 1 for c, b in w) for d, w in zip(directive, where)]
    view_a = "\n".join(l if k else " " * len(l) for l, k in zip(lines, keep_a))
    view_b = "\n".join(l if k else " " * len(l) for l, k in zip(lines, keep_b))
    return view_a, view_b, keep_a, keep_b


def def_name(header):
    """the name a function definition's header defines ("" when it is not one): the first name followed by '(' at the
    header's paren depth 0 that is not a keyword or an attribute"""
    if "=" in re.sub(r"\([^()]*\)", "", header) and "operator" not in header:
        return ""
    depth = 0
    for i, ch in enumerate(header):
        if ch == "(":
            m = None
            for m2 in DEF_NAME.finditer(header[:i + 1]):
                m = m2 if m2.end() == i + 1 else m
            if depth == 0 and m:
                name = re.sub(r"\s+", "", m.group(1))
                if name.split("::")[-1] not in KEYWORDS:
                    return name
            depth += 1
        elif ch == ")":
            depth -= 1
    return ""


def function_spans(code):
    """[(start, end, name)]: each function body's braces, from code (comments and strings blanked); a member defined in
    its class gets "Class::name"; blocks inside a function (lambdas, if, initialisers) are part of it"""
    stack, spans, last = [], [], 0
    for i, ch in enumerate(code):
        if ch == "{":
            header = code[last:i].strip()
            if any(k == "func" for k, _, _ in stack):
                stack.append(("block", "", i))
            else:
                m = CONTAINER.match(header)
                name = def_name(header)
                if m and not name:
                    stack.append(("class" if m.group(1) is not None and not header.startswith(("namespace", "extern"))
                                  else "ns", m.group(1) or "", i))
                elif name:
                    owner = [n for k, n, _ in stack if k == "class" and n]
                    stack.append(("func", "::".join(owner + [name]) if owner and "::" not in name else name, i))
                else:
                    stack.append(("block", "", i))
            last = i + 1
        elif ch == "}":
            if stack:
                kind, name, s = stack.pop()
                if kind == "func":
                    spans.append((s, i, name))
            last = i + 1
        elif ch == ";":
            last = i + 1
    return spans


def function_at(spans, pos):
    for s, e, name in spans:
        if s <= pos <= e:
            return name
    return "<file scope>"


def macrod_unit(rel):
    """FFNx's units, where fopen( is ffnx_fopen (ffnx_prelude.h, force-included by cmake/ffnx.cmake)"""
    if rel.startswith("external/FFNx/src/"):
        return True
    return rel.startswith("src/ffnx_port/") and rel.count("/") == 2 and rel.endswith(".cpp")


def hits_in(rel, text):
    code, code_s = strip(text)
    lines = text.split("\n")
    line_of = []
    for ln, line in enumerate(lines):
        line_of.extend([ln] * (len(line) + 1))
    undef = re.search(r"^\s*#\s*undef\s+fopen\b", code, re.M)
    undef_at = undef.start() if undef else None
    found = []
    view_a, view_b, keep_a, keep_b = branch_views(code)
    spans_a, spans_b = function_spans(view_a), function_spans(view_b)

    def add(pos, what):
        ln = line_of[pos]
        if lines[ln].lstrip().startswith("#"):   # a macro's definition
            return
        func = function_at(spans_a, pos) if keep_a[ln] else function_at(spans_b, pos) if keep_b[ln] else "<#elif>"
        found.append((ln + 1, func, what))

    for m in STREAM.finditer(code):
        add(m.start(), "std::" + m.group(1))
    for m in FS_CALL.finditer(code):
        add(m.start(), "std::filesystem::" + m.group(1))
    for m in RENAME_HELPER.finditer(code):
        before = code[code.rfind("\n", 0, m.start()) + 1:m.start()]
        if DECL_BEFORE.search(before):
            continue
        add(m.start(), m.group(1))
    for m in RAW_CALL.finditer(code):
        before = code[code.rfind("\n", 0, m.start()) + 1:m.start()]
        if DECL_BEFORE.search(before):
            continue
        name = m.group(1)
        if name == "remove":
            args = call_args(code_s, m.end() - 1)
            if args is not None and len(args) >= 3:   # std::remove(first, last, value): the algorithm
                continue
        add(m.start(), name)
    for m in OPEN_CREATE.finditer(code):
        args = call_args(code_s, m.end() - 1)
        if args and len(args) >= 2 and re.search(r"\bO_(CREAT|WRONLY|RDWR|TRUNC|APPEND)\b", args[1]):
            add(m.start(), "open(O_CREAT/O_WRONLY/O_RDWR)")
    for m in FOPEN.finditer(code):
        spelled = re.sub(r"\s+", "", m.group(1))
        plain = spelled == "fopen"
        if plain and macrod_unit(rel) and (undef_at is None or m.start() < undef_at):
            continue
        args = call_args(code_s, m.end() - 1)
        if not args or len(args) < 2:
            continue
        mode = args[1]
        lit = re.fullmatch(r'"([^"]*)"', mode)
        if lit and not re.search(r"[wa+]", lit.group(1)):
            continue
        add(m.start(), "fopen(%s)" % (mode if lit else "<mode>"))
    return found


def scanned_files():
    for tree, label in TREES:
        top = ROOT / tree
        if not top.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(str(top)):
            rel_dir = os.path.relpath(dirpath, str(top)).replace(os.sep, "/")
            rel_dir = "" if rel_dir == "." else rel_dir + "/"
            dirnames[:] = sorted(d for d in dirnames if not (label.startswith("external/FFNx") and "ff8" in d.lower()))
            for fn in sorted(filenames):
                if os.path.splitext(fn)[1] not in SUFFIXES:
                    continue
                rel = label + "/" + rel_dir + fn
                if rel.startswith(LAUNCHER):
                    continue
                if label.startswith("external/FFNx") and "ff8" in fn.lower():
                    continue
                if label.startswith("external/pcrecomp") and fn.endswith("_selftest.c"):
                    continue
                yield rel, os.path.join(dirpath, fn)


def all_hits():
    out = []
    for rel, path in scanned_files():
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
        for line, func, what in hits_in(rel, text):
            out.append((rel, line, func, what))
    return out


def check(hits, allowed):
    """the differences between the hits and the allow-list, as lines (none: they agree)"""
    got = Counter("%s:%s" % (rel, func) for rel, _, func, _ in hits)
    problems = []
    for key in sorted(set(got) | set(allowed)):
        want = allowed.get(key, (0, ""))[0]
        if got[key] == want:
            continue
        where = ["%s:%d %s" % (rel, line, what) for rel, line, func, what in hits if "%s:%s" % (rel, func) == key]
        if key not in allowed:
            problems.append("new write call(s) in %s (not in the allow-list): %s" % (key, "; ".join(where)))
        elif got[key] == 0:
            problems.append("%s is in the allow-list but has no write call now: take it out" % key)
        else:
            problems.append("%s: %d write call(s), the allow-list says %d: %s" % (key, got[key], want,
                                                                                    "; ".join(where)))
    return problems


def test_writers_match_the_allow_list():
    problems = check(all_hits(), ALLOWED)
    assert not problems, "\n".join(problems)


def test_every_entry_has_a_reason():
    for key, (n, why) in ALLOWED.items():
        assert n > 0 and why.strip(), key


NOTE_CALL = re.compile(r"\bff7_pathindex_note(?:_moved)?\s*\(|\bhle_path_changed\s*\(|"
                       r"\bhle_path_changed\b[\s\S]*\bchanged\s*\(")   # the last: pcrecomp's hook loaded, then called


def notes_in(text, func):
    """True when the function func (any definition of it, in either #if view) calls a note: ff7_pathindex_note(_moved),
    or pcrecomp's hle_path_changed (called directly, or loaded into a local `changed` and called)"""
    code, _ = strip(text)
    view_a, view_b, _, _ = branch_views(code)
    bodies = [view[s:e] for view in (view_a, view_b) for s, e, name in function_spans(view) if name == func]
    return any(NOTE_CALL.search(b) for b in bodies)


def test_notifying_entries_call_a_note():
    """an entry whose reason is "notifies" does call a note in that function"""
    missing = []
    for key, (_, why) in sorted(ALLOWED.items()):
        if not why.startswith("notifies"):
            continue
        rel, func = key.rsplit(":", 1) if "::" not in key.split(":", 1)[1] else key.split(":", 1)
        text = (ROOT / rel).read_text(encoding="utf-8", errors="replace")
        if not notes_in(text, func):
            missing.append(key)
    assert not missing, "listed as notifying, but no note call in: " + ", ".join(missing)
    # the check itself: a writer with no note is caught
    assert not notes_in("static void k_w(void) {\n    FILE *f = fopen(p, \"wb\");\n}\n", "k_w")
    assert notes_in("static void k_w(void) {\n    FILE *f = fopen(p, \"wb\");\n    if (f) hle_path_changed(p, 0);\n}\n",
                    "k_w")


def test_a_new_writer_fails(tmp_path):
    """a temp copy of a scanned file with one std::ofstream more: the check names it"""
    src = ROOT / "src" / "hle" / "ff7_kernel32.c"
    text = src.read_text(encoding="utf-8", errors="replace")
    extra = "\nstatic void k_new_writer(void) {\n    std::ofstream f(\"x\");\n}\n"
    copy = tmp_path / "ff7_kernel32.c"
    copy.write_text(text + extra, encoding="utf-8")
    hits = [(r, ln, fn, w) for r, ln, fn, w in all_hits() if r != "src/hle/ff7_kernel32.c"]
    hits += [("src/hle/ff7_kernel32.c", ln, fn, w) for ln, fn, w in hits_in("src/hle/ff7_kernel32.c", copy.read_text())]
    problems = check(hits, ALLOWED)
    assert len(problems) == 1 and "src/hle/ff7_kernel32.c:k_new_writer" in problems[0] and "std::ofstream" in \
        problems[0], problems


def test_the_detector():
    """what counts and what does not, on snippets"""
    sample = "\n".join([
        "void a(void) {",
        "    FILE *f = fopen(p, \"rb\");",                      # read: no
        "    FILE *g = fopen(p, \"wb\");",                      # write: yes
        "    FILE *h = fopen(p, mode);",                        # a mode not a literal: yes
        "    v.erase(std::remove(v.begin(), v.end(), 'x'), v.end());",   # the algorithm: no
        "    list.remove(x);",                                  # a member: no
        "    // rename(a, b) in a comment: no",
        "    log(\"cannot unlink(x)\");",                       # in a string: no
        "    int fd = open(p, O_WRONLY | O_CREAT, 0644);",      # yes
        "    int rd = open(p, O_RDONLY);",                      # no
        "    std::filesystem::create_directories(d);",          # yes
        "    if (::unlink(p) == 0) {}",                         # yes
        "}",
        "bool remove(const std::string &s);",                   # a declaration: no
    ])
    got = [(ln, fn, w) for ln, fn, w in hits_in("src/x/sample.c", sample)]
    assert sorted(w for _, _, w in got) == sorted(["fopen(\"wb\")", "fopen(<mode>)", "open(O_CREAT/O_WRONLY/O_RDWR)",
                                                    "std::filesystem::create_directories", "unlink"]), got
    assert all(fn == "a" for _, fn, _ in got), got
    # in an FFNx unit, fopen is ffnx_fopen until an #undef
    ffnx = "void b() {\n    fopen(p, \"wb\");\n}\n#undef fopen\nvoid c() {\n    fopen(p, \"wb\");\n}\n"
    got = hits_in("external/FFNx/src/x.cpp", ffnx)
    assert [(fn, w) for _, fn, w in got] == [("c", "fopen(\"wb\")")], got
    # a function head split over #ifdef branches (each with its own "{"): named in each branch, and the next one too
    split = "\n".join([
        "#ifdef X",
        "void d(int a) {",
        "    unlink(p);",
        "#else",
        "void d(long a) {",
        "    rmdir(p);",
        "#endif",
        "}",
        "void e(void) {",
        "    mkdir(p, 0775);",
        "}",
    ])
    got = hits_in("src/x/split.c", split)
    assert [(fn, w) for _, fn, w in got] == [("d", "unlink"), ("d", "rmdir"), ("e", "mkdir")], got


def test_no_launcher_calls_in_game():
    """LAUNCHER's reason: the game's sources call no launcher code (ff7l::, the launcher core's namespace)"""
    for rel, path in scanned_files():
        if not rel.startswith(("src/host/", "src/hle/", "src/mods/", "src/ffnx_port/")):
            continue
        with open(path, encoding="utf-8", errors="replace") as f:
            code, _ = strip(f.read())
        assert not re.search(r"\bff7l\s*::", code), rel


if __name__ == "__main__":
    for rel, line, func, what in all_hits():
        print("%s:%d  %s:%s  %s" % (rel, line, rel, func, what))
    problems = check(all_hits(), ALLOWED)
    print("\n".join(problems) if problems else "allow-list: agrees")
    sys.exit(1 if problems else 0)
