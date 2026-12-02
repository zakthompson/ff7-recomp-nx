#!/usr/bin/env python3
"""Find raw guest<->host casts that bypass G2H/H2G/G2HT (runtime/recomp32/guest_mem.h).

Flags, outside guest_mem.{h,c}, guest_mem_posix.c and the allowlist:
  (T *)(uintptr_t)expr                 guest address used as a host pointer
  (uint32_t)(uintptr_t)expr            host pointer squeezed into a guest address
  reinterpret_cast<T *>(static_cast<uintptr_t>(x)) / (uintptr_t)(x) / reinterpret_cast<uintptr_t>
  static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)) and (uint32_t)reinterpret_cast<uintptr_t>(p)
  (T *)0x9ADE28, (T **)0x9ADE28        rule hex-literal-ptr: a game address (5+ hex digits) as a
                                       host pointer, which no compiler warning catches

A line carrying a `/* host-only */` marker is exempt (pure host pointer work, e.g. pthread ids).
Allowlist lines are `path:pattern  # why`; path is a suffix/glob of the file path and pattern
is a regex searched in the offending source line.

Usage: lint_guest_casts.py [--allow FILE] <files or dirs...>   exit 1 if any finding, 2 on a missing path or no files.
"""
import argparse
import fnmatch
import os
import re
import sys

EXEMPT_FILES = {"guest_mem.h", "guest_mem.c", "guest_mem_posix.c"}
EXTS = (".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".inl")
MARKER = "host-only"

_Q = r"(?:(?:const|volatile)\s+)*"
_UPTR = r"\(\s*(?:std::)?uintptr_t\s*\)"
_U32 = r"\(\s*(?:u?int32_t|uint32|u32|unsigned(?:\s+int)?|DWORD)\s*\)"
_CAST_UPTR = r"static_cast\s*<\s*(?:std::)?uintptr_t\s*>\s*\(|reinterpret_cast\s*<\s*(?:std::)?uintptr_t\s*>\s*\("
# Win32 integer typedefs: (DWORD_PTR)(uintptr_t)p is integer to integer, not a pointer cast
# (DWORD itself is the 32-bit truncation rule below)
_INT_TYPEDEFS = (r"DWORD_PTR|UINT_PTR|ULONG_PTR|INT_PTR|LONG_PTR|SIZE_T|SSIZE_T|DWORD64|DWORDLONG|ULONGLONG|"
                 r"LONGLONG|ULONG64|LONG64|UINT64|INT64|QWORD|UINT|INT|ULONG|LONG|WORD|BYTE|BOOL|SHORT|USHORT|"
                 r"UCHAR|CHAR|DWORD")
PATTERNS = [
    # (T *)(uintptr_t)expr, incl. (const volatile char *), (struct foo **), and a one-letter
    # template parameter (T *)
    # (also template arguments: (gptr<T> *)(uintptr_t)x, (std::vector<char *> *)(uintptr_t)x)
    re.compile(r"\(\s*" + _Q + r"[A-Za-z_](?:[\w:\s<>,*]*?[\w>])?\s*\*[\s*]*(?:const\s*)?\)\s*" + _UPTR),
    # (LPVOID)(uintptr_t)x: a typedef'd pointer type (Win32 style, ALL CAPS) that is not an integer typedef
    re.compile(r"\(\s*(?!(?:" + _INT_TYPEDEFS + r")\s*\))[A-Z][A-Z0-9_]*\s*\)\s*" + _UPTR),
    # (uint32_t)(uintptr_t)expr
    re.compile(_U32 + r"\s*\(\s*(?:std::)?(?:uintptr_t|intptr_t|size_t)\s*\)"),
    # (uint32_t)reinterpret_cast<uintptr_t>(p) / static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p))
    re.compile(_U32 + r"\s*reinterpret_cast\s*<\s*(?:std::)?uintptr_t\s*>"),
    re.compile(r"static_cast\s*<\s*(?:u?int32_t|uint32|u32|unsigned(?:\s+int)?)\s*>\s*\(\s*(?:" + _CAST_UPTR + r")"),
    # reinterpret_cast<T *>(static_cast<uintptr_t>(x)) / reinterpret_cast<T *>((uintptr_t)x)
    re.compile(r"reinterpret_cast\s*<[^<>;]*\*\s*>\s*\(\s*(?:" + _CAST_UPTR + r"|" + _UPTR + r")"),
]

# rule hex-literal-ptr (outside comments and strings, like every rule); any pointer depth,
# (T *), (T **), (const T * const *) (ruling M2-R15)
HEX_LITERAL_PTR = re.compile(r"\(\s*[A-Za-z_][\w\s:<>]*\*(?:\s*(?:const\s*)?\*)*\s*(?:const\s*)?\)\s*0x[0-9A-Fa-f]{5,}")


_U32_OPEN = re.compile(_U32 + r"\s*\(")
_INNER_PTR = re.compile(r"\(\s*(?:std::)?(?:uintptr_t|intptr_t)\s*\)|(?:static|reinterpret)_cast\s*<\s*(?:std::)?u?intptr_t\s*>")


def balanced_u32_hits(clean):
    """Offsets of `(uint32_t)( ... (uintptr_t)p ... )`: the truncated operand holds a pointer cast."""
    for m in _U32_OPEN.finditer(clean):
        i, depth = m.end(), 1
        while i < len(clean) and depth:
            depth += (clean[i] == "(") - (clean[i] == ")")
            i += 1
        if _INNER_PTR.search(clean, m.end(), i):
            yield m.start()


def strip_noise(src):
    """Blank out comments, string and char literals, keeping every newline (and column)."""
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        two = src[i:i + 2]
        if two == "//":
            while i < n and src[i] != "\n":
                out.append(" "); i += 1
        elif two == "/*":
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in src[i:j])); i = j
        elif c in "\"'":
            q = c; out.append(q); i += 1
            while i < n and src[i] != q and src[i] != "\n":
                if src[i] == "\\" and i + 1 < n and src[i + 1] != "\n":
                    out.append("  "); i += 2
                else:
                    out.append(" "); i += 1
            if i < n and src[i] == q:
                out.append(q); i += 1
        else:
            out.append(c); i += 1
    return "".join(out)


def load_allow(path):
    rules = []
    if not path or not os.path.exists(path):
        return rules
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.split("#", 1)[0].strip()
            if not line or ":" not in line:
                continue
            fpat, pat = line.split(":", 1)
            rules.append((fpat.strip(), re.compile(pat.strip())))
    return rules


def allowed(path, text, rules):
    p = path.replace("\\", "/")
    for fpat, rx in rules:
        if (p == fpat or p.endswith("/" + fpat) or fnmatch.fnmatch(p, fpat)) and rx.search(text):
            return True
    return False


def scan_text(path, src, rules=()):
    """Return [(line, text)] findings for one file's source."""
    return [(ln, text) for ln, _, text in scan_findings(path, src, rules)]


def scan_findings(path, src, rules=()):
    """Return [(line, rule, text)] findings for one file's source; rule is "cast" or "hex-literal-ptr"."""
    if os.path.basename(path) in EXEMPT_FILES:
        return []
    raw_lines = src.split("\n")
    clean = strip_noise(src)
    line_starts, pos = [], 0
    for ln in clean.split("\n"):
        line_starts.append(pos); pos += len(ln) + 1
    seen, found = set(), []
    starts = [(m.start(), "cast") for rx in PATTERNS for m in rx.finditer(clean)]
    starts += [(st, "cast") for st in balanced_u32_hits(clean)]
    starts += [(m.start(), "hex-literal-ptr") for m in HEX_LITERAL_PTR.finditer(clean)]
    for st, rule in sorted(starts):
        if True:
            lineno = clean.count("\n", 0, st) + 1
            if lineno in seen:
                continue
            text = raw_lines[lineno - 1].strip()
            # marker may sit on the line or on the next line of a wrapped statement end
            if MARKER in raw_lines[lineno - 1] or allowed(path, raw_lines[lineno - 1], rules):
                continue
            seen.add(lineno)
            found.append((lineno, rule, text))
    return sorted(found)


def iter_files(paths):
    for p in paths:
        if os.path.isdir(p):
            for root, dirs, files in os.walk(p):
                dirs.sort()
                for fn in sorted(files):
                    if fn.endswith(EXTS):
                        yield os.path.join(root, fn)
        elif os.path.exists(p):
            yield p
        else:
            raise FileNotFoundError(p)


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--allow", default=os.path.join(here, "..", "config", "guest_casts_allow.txt"))
    ap.add_argument("paths", nargs="+")
    a = ap.parse_args(argv)
    rules = load_allow(a.allow)
    total = nfiles = 0
    try:
        files = list(iter_files(a.paths))
    except FileNotFoundError as e:
        print(f"lint_guest_casts: no such path: {e}", file=sys.stderr)
        return 2
    for f in files:
        nfiles += 1
        with open(f, encoding="utf-8", errors="replace") as fh:
            src = fh.read()
        for lineno, rule, text in scan_findings(f, src, rules):
            tag = "" if rule == "cast" else f" [{rule}]"
            print(f"{f}:{lineno}: raw guest cast{tag}: {text}")
            total += 1
    if nfiles == 0:
        print("lint_guest_casts: no source files scanned", file=sys.stderr)
        return 2
    print(f"{total} raw guest cast finding(s)")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
