#!/usr/bin/env python3
"""The public-readiness scan: what the repo would show the world, before it is made public (docs/RELEASING.md).

usage: public_scan.py tree    [--repo DIR] [--json]
       public_scan.py history [--repo DIR] [--json]

tree     every text file and every symlink's target in HEAD's tree (read from git: what a push publishes, whatever
         the working tree holds), for:
           home       a home folder's path: /Users/<name>, /home/<name>, C:\\Users\\<name> ("Users" in any case; a
                      Windows name may hold spaces; a placeholder name such as "player", "runner" or "x", see
                      PLACEHOLDER_USERS, is not anyone's home)
           volume     a named macOS disk's path: /Volumes/<name>
           lan-ip     a private IPv4: 10.x.x.x, 172.16-31.x.x, 192.168.x.x (192.0.2.x, TEST-NET-1, is not one)
           secret     a token or key: GitHub (ghp_..., github_pat_...), AWS (AKIA...), a PEM or PGP private key, Slack
                      (xoxa-/xoxb-/xoxp-...), Anthropic (sk-ant-...)
           scratch    any tracked file under .superpowers/ (the working notes; whatever it holds)
         and the messages of HEAD's commits that no remote has yet (`git rev-list HEAD --not --remotes`), for the home,
         volume, lan-ip and secret patterns: they can still be reworded, and no marker allows a hit there.
         Binary files (a NUL in the first 8 KiB) are not read: the scan targets the maintainer's machine, not the
         build strings third-party binaries carry. Exit 1 on any hit.
history  every blob in `git rev-list --objects --all` (git cat-file --batch, sizes first), for:
           large      over 5 MB
           game-data  a game file's name (.lgp, .fgt, .flevel, the names in builder/ff7nx/check.py's REQUIRED and
                      EXE_NAMES), an LGP archive by its magic, a .exe or .dll with an MZ header, or any blob that is a
                      PE image (MZ, then PE\\0\\0)
           secret     the patterns above, over every blob's bytes and every commit's and tag's message
         Exit 1 on any of those. The home, volume and lan-ip patterns are counted over the history's text blobs and
         reported by file name, and allowed: the history stays as it is (the release spec, section 10, Q1).

The report names the file, the line and the kind; the value is always masked (/Users/<user>/, /Volumes/<volume>,
<private-ipv4>, <github token>, ...), never printed, in the text report and in --json alike.

Allowed lines: on a line holding "public-scan: allow" (in a comment), and in a test file (tests/**/test_*) with
"public-scan: allow-file" in its first 5 lines (the scanners' own tests, whose fixtures are what they look for), the
home, volume and lan-ip hits are allowed. A secret is never allowed. Allowed hits are counted, never shown;
docs/release/public-scan.md lists each marker's use.
"""
import argparse
import importlib.util
import json
import os
import re
import subprocess
import sys
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LINE_MARKER = "public-scan: allow"
FILE_MARKER = "public-scan: allow-file"
FILE_MARKER_LINES = 5
LARGE = 5 * 1024 * 1024
READ_MAX = 64 * 1024 * 1024      # a blob over this is only counted as large, not read
TEXT_PROBE = 8192

# Names in a home path that are nobody's home: the placeholders and CI runners the tests and docs use.
PLACEHOLDER_USERS = frozenset(("user", "username", "you", "me", "player", "someone", "x", "dev", "runner",
                               "runneradmin", "builder", "packer", "maintainer", "shared", "public", "default"))
_NAME = r"[^\s/\\'\"`<>${}%*()\[\]|;,]+"   # no variable ($USER, %USERNAME%) or placeholder (<user>)
_OCT = r"(?:25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)"
# Each pattern starts with a literal, so re's prefix search keeps a 100 MB history quick; the boundaries a lookbehind
# would check (a drive letter before ":", no word character or dot before an address) are checked in _found.
# A home path ends at a separator, a word boundary or the line's end (HOME=/Users/<name>); "Users" in any case
# (/users/, c:\users\); a Windows user name may hold spaces when a separator follows it (C:\Users\<first> <last>\).
_END = r"(?:[/\\]|\b|$)"
HOME_RE = re.compile(r"/(?P<root>(?i:users)|home)/(?P<name>" + _NAME + r")" + _END, re.M)
WIN_HOME_RE = re.compile(r":(?P<sep>\\{1,2}|/)(?i:users)(?:\\{1,2}|/)"
                         r"(?:(?P<spaced>" + _NAME + r"(?: " + _NAME + r")+)(?:\\{1,2}|/)"
                         r"|(?P<name>" + _NAME + r")" + _END + r")", re.M)
VOLUME_RE = re.compile(r"/Volumes/[A-Za-z0-9][^\s/\\'\"`<>]*")
IP_RE = re.compile(r"(?:10\." + _OCT + r"\." + _OCT + r"\." + _OCT
                   + r"|192\.168\." + _OCT + r"\." + _OCT
                   + r"|172\.(?:1[6-9]|2\d|3[01])\." + _OCT + r"\." + _OCT + r")(?!\.?\d)(?!\w)")
SECRETS = (   # (name, pattern), over bytes: a text file's and a blob's alike
    ("github token", rb"gh[pousr]_[A-Za-z0-9]{36}"),
    ("github token", rb"github_pat_[A-Za-z0-9_]{22,}"),
    ("aws key", rb"AKIA[0-9A-Z]{16}(?![0-9A-Z])"),
    ("private key", rb"-----BEGIN (?:[A-Z0-9]+ )*PRIVATE KEY(?: BLOCK)?-----"),   # PEM, OpenSSH, PGP
    ("slack token", rb"xox[abp]-[A-Za-z0-9-]{10,}"),
    ("anthropic key", rb"sk-ant-[A-Za-z0-9_-]{20,}"),
)
SECRET_RES = [(name, re.compile(p)) for name, p in SECRETS]
PATH_KINDS = ("home", "volume", "lan-ip")
TREE_KINDS = PATH_KINDS + ("secret", "scratch")
SCRATCH_RE = re.compile(r"(?:^|/)\.superpowers(?:/|$)")   # a folder that is never published

GAME_EXTS = (".lgp", ".fgt", ".flevel")
PE_EXTS = (".exe", ".dll")
LGP_MAGIC = b"\0\0SQUARESOFT"   # an LGP archive's first bytes, whatever its name


def _game_names():
    """The FF7 file names the builder requires (builder/ff7nx/check.py), as base names."""
    spec = importlib.util.spec_from_file_location("ff7nx_check", os.path.join(ROOT, "builder", "ff7nx", "check.py"))
    check = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(check)
    return frozenset([r.rsplit("/", 1)[-1].lower() for r in check.REQUIRED] + [n.lower() for n in check.EXE_NAMES])


GAME_NAMES = _game_names()


# ---- matching and masking

def _found(text):
    """[(start, end, kind, masked)] for the home, volume and lan-ip patterns in text, in order."""
    out = []
    for m in WIN_HOME_RE.finditer(text):
        i = m.start()
        drive = i > 0 and text[i - 1].isascii() and text[i - 1].isalpha()
        name = m.group("spaced") or m.group("name")
        if drive and name.lower() not in PLACEHOLDER_USERS:
            sep = m.group("sep")
            tail = sep if m.group(0)[-1] in "/\\" else ""
            out.append((i - 1, m.end(), "home", f"<drive>:{sep}Users{sep}<user>{tail}"))
    win = [(a, b) for a, b, _, _ in out]
    for m in HOME_RE.finditer(text):
        if any(a <= m.start() < b for a, b in win):   # C:/Users/<name>/: the Windows match has it
            continue
        if m.group("name").lower() not in PLACEHOLDER_USERS:
            tail = "/" if m.group(0)[-1] in "/\\" else ""
            out.append((m.start(), m.end(), "home", f"/{m.group('root')}/<user>{tail}"))
    out += [(m.start(), m.end(), "volume", "/Volumes/<volume>") for m in VOLUME_RE.finditer(text)]
    for m in IP_RE.finditer(text):
        i = m.start()
        if i == 0 or not (text[i - 1].isalnum() or text[i - 1] in "_."):
            out.append((i, m.end(), "lan-ip", "<private-ipv4>"))
    return sorted(out)


def path_hits(line):
    """[(kind, masked)] for the home, volume and lan-ip patterns in a line of text."""
    return [(k, masked) for _, _, k, masked in _found(line)]


def secret_hits(data):
    """[(kind, masked)] for the secret patterns in bytes."""
    return [("secret", f"<{name}>") for name, r in SECRET_RES for _ in r.finditer(data)]


def mask(text):
    """text with every value the scan looks for replaced by its mask (for file names and the like)."""
    for name, p in SECRETS:
        text = re.sub(p.decode(), f"<{name}>", text)
    out, at = [], 0
    for start, end, _, masked in _found(text):
        if start >= at:
            out += [text[at:start], masked]
            at = end
    return "".join(out) + text[at:]


def is_text(data):
    return b"\0" not in data[:TEXT_PROBE]


def file_marked(rel, lines):
    """A test file (tests/**/test_*) with the file marker in its first lines."""
    base = rel.rsplit("/", 1)[-1]
    return (rel.startswith("tests/") and base.startswith("test_")
            and any(FILE_MARKER in ln for ln in lines[:FILE_MARKER_LINES]))


def scan_text(rel, data):
    """(hits [(line, kind, masked)], allowed count) for a text file's bytes."""
    text = data.decode("utf-8", errors="replace")
    if not (HOME_RE.search(text) or WIN_HOME_RE.search(text) or VOLUME_RE.search(text) or IP_RE.search(text)
            or any(r.search(data) for _, r in SECRET_RES)):
        return [], 0   # the common case, without a line-by-line pass
    lines = text.splitlines()
    whole = file_marked(rel, lines)
    hits, allowed = [], 0
    for i, line in enumerate(lines, 1):
        paths = path_hits(line)
        if paths and (whole or LINE_MARKER in line):   # a marker exempts paths and addresses, never a secret
            allowed += len(paths)
            paths = []
        hits += [(i, k, m) for k, m in paths + secret_hits(line.encode("utf-8", errors="replace"))]
    return hits, allowed


# ---- git

def git(repo, *args, data=None):
    return subprocess.run(["git", "-C", repo, *args], input=data, capture_output=True, check=True).stdout


def batch(repo, shas, fmt=None):
    """Yield (sha, type, size, content-or-None) for each sha from one git cat-file --batch(-check) process."""
    cmd = ["git", "-C", repo, "cat-file", f"--batch-check={fmt}" if fmt else "--batch"]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def feed():
        try:
            for s in shas:
                p.stdin.write(s.encode() + b"\n")
        finally:
            p.stdin.close()
    t = threading.Thread(target=feed, daemon=True)
    t.start()
    out = p.stdout
    for _ in shas:
        header = out.readline().decode().split()
        if fmt:
            yield header
            continue
        sha, typ, size = header[0], header[1], int(header[2])
        content = out.read(size)
        out.read(1)   # the newline after the content
        yield sha, typ, size, content
    t.join()
    p.wait()


# ---- tree

def scan_tree(repo, rev="HEAD"):
    """The files of a commit (HEAD: what a push publishes), read from git, not from the working tree: a file deleted
    or fixed only in the working tree is scanned as it is committed."""
    try:
        listing = git(repo, "ls-tree", "-r", "-z", rev)
    except subprocess.CalledProcessError:   # no commit yet
        return [], 0
    entries = {}
    for entry in listing.split(b"\0"):
        if not entry:
            continue
        meta, rel = entry.split(b"\t", 1)
        mode, typ, sha = meta.decode().split()
        if typ == "blob":   # a submodule (commit) is its own repo
            entries[sha] = entries.get(sha, []) + [(mode, rel.decode("utf-8", errors="replace"))]
    hits, allowed = scan_messages(repo, rev), 0
    hits += [(rel, "tracked", "scratch", "a file under .superpowers/")
             for named in entries.values() for _, rel in named if SCRATCH_RE.search(rel)]
    for sha, _, _, data in batch(repo, list(entries)):
        for mode, rel in entries[sha]:
            if mode == "120000":   # a symlink: the blob is its target
                target = data.decode("utf-8", "replace")
                hits += [(rel, "symlink", k, m) for k, m in path_hits(target) + secret_hits(data)]
            elif is_text(data):
                h, a = scan_text(rel, data)
                hits += [(rel, ln, k, m) for ln, k, m in h]
                allowed += a
    hits.sort(key=lambda h: (h[0], str(h[1])))
    return hits, allowed


def scan_messages(repo, rev="HEAD"):
    """Hits in the messages of rev's commits that are on no remote: a push publishes them with the files."""
    shas = git(repo, "rev-list", rev, "--not", "--remotes").decode().split()
    hits = []
    for sha, _, _, data in batch(repo, shas):
        message = data.partition(b"\n\n")[2].decode("utf-8", errors="replace")   # after the header (names, dates)
        for i, line in enumerate(message.splitlines(), 1):
            found = path_hits(line) + secret_hits(line.encode("utf-8", errors="replace"))
            hits += [(f"commit {sha[:12]} (message)", i, k, m) for k, m in found]
    return hits


def tree_report(repo, as_json):
    hits, allowed = scan_tree(repo)
    counts = {k: sum(1 for h in hits if h[2] == k) for k in TREE_KINDS}
    files = sorted({h[0] for h in hits})   # a commit message counts as one
    if as_json:
        print(json.dumps({"mode": "tree", "counts": counts, "allowed": allowed,
                          "hits": [{"file": mask(f), "line": ln, "kind": k, "masked": m} for f, ln, k, m in hits]},
                         indent=1))
    else:
        print(f"public_scan tree: {len(hits)} hits in {len(files)} files; {allowed} allowed by a marker")
        for f, ln, k, m in hits:
            if ln == "symlink":
                print(f"  {mask(f)}: {k} {m} (a tracked symlink's target)")
            elif ln == "tracked":
                print(f"  {mask(f)}: {k} {m}")
            else:
                print(f"  {mask(f)}:{ln}: {k} {m}")
        print("  counts: " + ", ".join(f"{k} {n}" for k, n in counts.items()))
    return 1 if hits else 0


# ---- history

def game_reason(name, data):
    """Why a blob is game data, or None."""
    base = name.rsplit("/", 1)[-1].lower()
    ext = os.path.splitext(base)[1]
    if ext in GAME_EXTS:
        return f"a game archive name ({ext})"
    if base in GAME_NAMES:
        return "an FF7 file name (builder/ff7nx/check.py)"
    if data.startswith(LGP_MAGIC):
        return "an LGP archive (its magic)"
    if data[:2] == b"MZ":
        if ext in PE_EXTS:
            return f"a {ext} with an MZ header"
        if len(data) >= 0x40:
            off = int.from_bytes(data[0x3c:0x40], "little")
            if data[off:off + 4] == b"PE\0\0":
                return "a PE image (MZ, PE)"
    return None


def scan_history(repo):
    names, order = {}, []
    for line in git(repo, "rev-list", "--objects", "--all").decode("utf-8", "replace").splitlines():
        sha, _, name = line.partition(" ")
        if sha not in names:
            names[sha] = name
            order.append(sha)
    kinds = {}
    for sha, typ, size in batch(repo, order, "%(objectname) %(objecttype) %(objectsize)"):
        kinds[sha] = (typ, int(size))
    fail, counts, files = [], {k: 0 for k in PATH_KINDS}, {}
    allowed = 0
    stats = {"blobs": 0, "bytes": 0, "commits": 0, "tags": 0}
    readable = [s for s in order if kinds[s][0] in ("blob", "commit", "tag") and kinds[s][1] <= READ_MAX]
    for s in order:
        typ, size = kinds[s]
        if typ == "blob":
            stats["blobs"] += 1
            stats["bytes"] += size
            if size > LARGE:
                fail.append((s, names[s], "large", f"{size / 1048576:.1f} MB"))
    for sha, typ, size, data in batch(repo, readable):
        name = names[sha]
        if typ != "blob":
            stats["commits" if typ == "commit" else "tags"] += 1
            fail += [(sha, f"({typ} message)", k, m) for k, m in secret_hits(data)]
            continue
        why = game_reason(name, data)
        if why:
            fail.append((sha, name, "game-data", why))
        fail += [(sha, name, k, m) for k, m in secret_hits(data)]
        if is_text(data):
            h, a = scan_text(name, data)
            allowed += a
            for _, k, _ in h:
                if k in counts:
                    counts[k] += 1
                    files.setdefault(name, {}).setdefault(k, 0)
                    files[name][k] += 1
    return fail, counts, files, allowed, stats


def history_report(repo, as_json):
    fail, counts, files, allowed, stats = scan_history(repo)
    fail.sort(key=lambda h: (h[1], h[2]))
    if as_json:
        print(json.dumps({"mode": "history", "stats": stats, "allowed": allowed, "counts": counts,
                          "fail": [{"blob": s[:12], "file": mask(n), "kind": k, "masked": m} for s, n, k, m in fail],
                          "files": {mask(n): c for n, c in sorted(files.items())}}, indent=1))
    else:
        print(f"public_scan history: {stats['blobs']} blobs ({stats['bytes'] / 1048576:.1f} MB), {stats['commits']} "
              f"commits, {stats['tags']} tags")
        if fail:
            print(f"  FAIL: {len(fail)} secret, game-data or large hits (exit 1):")
            for s, n, k, m in fail:
                print(f"    {s[:12]} {mask(n)}: {k} {m}")
        else:
            print("  no secret, game data or large blob")
        print("  paths and addresses (reported, allowed: the history stays as it is): "
              + ", ".join(f"{k} {n}" for k, n in counts.items())
              + f" in {len(files)} files; {allowed} more allowed by a marker")
        for n, c in sorted(files.items()):
            print(f"    {mask(n)}: " + ", ".join(f"{k} {v}" for k, v in c.items()))
    return 1 if fail else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("mode", choices=("tree", "history"))
    ap.add_argument("--repo", default=None, help="the git repo (default: the one this script is in)")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    repo = a.repo or ROOT
    try:
        repo = git(repo, "rev-parse", "--show-toplevel").decode().strip()
    except subprocess.CalledProcessError:
        print(f"public_scan: {mask(repo)} is not a git repo", file=sys.stderr)
        return 2
    return tree_report(repo, a.json) if a.mode == "tree" else history_report(repo, a.json)


if __name__ == "__main__":
    sys.exit(main())
