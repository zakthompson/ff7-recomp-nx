#!/usr/bin/env python3
"""A stand-in LLVM for the builder tests (no compiler runs): fakecc.py <tool> <args...>, tool clang or ld.lld.

Every call appends [tool, args...] as one JSON line to $FAKECC_LOG (under a lock on Windows, where an append is not
atomic and the builder's compiles run at once). `--version` prints the version line the builder
reads ($FAKECC_VERSION; ld.lld prints GNU ld's line when $FAKECC_LD_FLAVOUR is gnu).
clang -c writes a minimal ELF64 AArch64 relocatable (fake_object: a header and no sections, so no symbols) followed
by the source's bytes, and exits 1 when the source holds `#error` (30 lines of noise first, so the builder's 20-line
tail is visible). A source holding `#sleep` takes SLEEP_SECONDS first (a compile still running at a Ctrl-C), its
process id appended to $FAKECC_LOG.sleeping first (a test checks it ended); one holding `#sigkill` (POSIX) kills itself
with SIGKILL, as macOS's Gatekeeper kills a quarantined clang.
ld.lld -r copies its one input object to -o. Otherwise ld.lld reads its @response file as LLVM's GNU (POSIX)
tokenizer does (gnu_tokenize: what --rsp-quoting=posix picks on every host), logs the objects it read as
["ld.lld.rsp", objects...], exits 1 if one is missing, writes the -Map= file (the objects, one per line) and copies
$FAKECC_ELF (default tests/builder/data/nro/tiny.elf) to -o.
"""
import json
import os
import shutil
import signal
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TINY_ELF = os.path.join(HERE, "data", "nro", "tiny.elf")
SLEEP_SECONDS = 30
_EHDR = struct.Struct("<16sHHIQQQIHHHHHH")


def fake_object(payload: bytes) -> bytes:
    """An ELF64 AArch64 ET_REL header with no section table (elf.py reads it: no symbols), then payload."""
    ident = b"\x7fELF" + bytes([2, 1, 1]) + bytes(9)
    return _EHDR.pack(ident, 1, 183, 1, 0, 0, 0, 0, 64, 0, 0, 64, 0, 0) + payload


def gnu_tokenize(src: str) -> list:
    """llvm::cl::TokenizeGNUCommandLine: whitespace separates; a backslash takes the next character as it is (inside
    quotes too); single and double quotes group."""
    out, tok, i, n = [], [], 0, len(src)
    while i < n:
        c = src[i]
        if not tok and c.isspace():
            i += 1
            continue
        if c == "\\" and i + 1 < n:
            tok.append(src[i + 1])
            i += 2
            continue
        if c in "'\"":
            i += 1
            while i < n and src[i] != c:
                if src[i] == "\\" and i + 1 < n:
                    i += 1
                tok.append(src[i])
                i += 1
            i += 1
            continue
        if c.isspace():
            out.append("".join(tok))
            tok = []
        else:
            tok.append(c)
        i += 1
    if tok:
        out.append("".join(tok))
    return out


def append(log, line):
    """line appended to log. POSIX's O_APPEND write is one atomic step; Windows' is a seek and a write, so there a
    lock file serialises the parallel compiles' appends."""
    if os.name != "nt":
        with open(log, "a", encoding="utf-8") as f:
            f.write(line)
        return
    import msvcrt
    with open(log + ".lock", "a+b") as lk:
        lk.seek(0)
        msvcrt.locking(lk.fileno(), msvcrt.LK_LOCK, 1)   # retries for 10 s
        try:
            with open(log, "a", encoding="utf-8") as f:
                f.write(line)
        finally:
            lk.seek(0)
            msvcrt.locking(lk.fileno(), msvcrt.LK_UNLCK, 1)


def clang(args):
    if args == ["--version"]:
        print(f"clang version {os.environ.get('FAKECC_VERSION', '23.1.5')} (fake)\nTarget: x86_64-unknown-fake")
        return 0
    src, out = args[args.index("-c") + 1], args[args.index("-o") + 1]
    with open(src, "rb") as f:
        text = f.read()
    if b"#error" in text:
        for i in range(30):
            print(f"{src}:{i + 1}: note: noise line {i}", file=sys.stderr)
        print(f"{src}:3:2: error: #error the lifted code is refused", file=sys.stderr)
        return 1
    if b"#sigkill" in text:
        os.kill(os.getpid(), signal.SIGKILL)
    if b"#sleep" in text:
        if os.environ.get("FAKECC_LOG"):
            append(os.environ["FAKECC_LOG"] + ".sleeping", f"{os.getpid()}\n")
        time.sleep(SLEEP_SECONDS)
    with open(out, "wb") as f:
        f.write(fake_object(text))
    return 0


def ld(args, log):
    if args == ["--version"]:
        v = os.environ.get("FAKECC_VERSION", "23.1.5")
        if os.environ.get("FAKECC_LD_FLAVOUR") == "gnu":
            print(f"GNU ld (Arm GNU Toolchain fake) 2.43.1 for LLVM {v}")
        else:
            print(f"LLD {v} (fake) (compatible with GNU linkers)")
        return 0
    out = args[args.index("-o") + 1]
    if "-r" in args:   # a relocatable link (the self-test's): the one input object copied to -o
        (obj,) = [a for i, a in enumerate(args) if a not in ("-r", "-o") and args[i - 1] != "-o"]
        shutil.copyfile(obj, out)
        return 0
    rsp = next(a[1:] for a in args if a.startswith("@"))
    with open(rsp, encoding="utf-8") as f:
        objs = gnu_tokenize(f.read())
    if log:
        append(log, json.dumps(["ld.lld.rsp"] + objs) + "\n")
    for o in objs:
        if not os.path.isfile(o):
            print(f"ld.lld: error: cannot open {o}: No such file or directory", file=sys.stderr)
            return 1
    for a in args:
        if a.startswith("-Map="):
            with open(a[len("-Map="):], "w", encoding="utf-8") as f:
                f.write("\n".join(objs) + "\n")
    shutil.copyfile(os.environ.get("FAKECC_ELF", TINY_ELF), out)
    return 0


def main():
    tool, args = sys.argv[1], sys.argv[2:]
    log = os.environ.get("FAKECC_LOG")
    if log:
        append(log, json.dumps([tool] + args) + "\n")
    if tool == "clang":
        return clang(args)
    if tool == "ld.lld":
        return ld(args, log)
    print(f"fakecc: unknown tool {tool}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
