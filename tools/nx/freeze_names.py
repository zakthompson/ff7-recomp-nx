#!/usr/bin/env python3
"""The freeze watcher's pictures (FF7_PERF=1, S1c Task 27: src/nx/nx_freeze.c) with names for their addresses.

  freeze_names.py <nx.log> <ff7-recomp-nx.elf> [--addr2line PATH]

The ELF must be the one of the NRO that wrote the log (the builder leaves it in <out>/.work, build_nx.sh in build/nx1-game).
Each "nx: perf: freeze play|load N of M at S s: ..." line is printed as it is, then each thread's stack, the innermost function first:
where it was (pc), the function's caller (lr, when the chain does not have it: a function without a frame record), and up to 12 callers.
A return address is looked up one instruction back, where the call is. An address outside of the program's code stays a number.
docs/NX_NOTES.md "The freeze watcher" says how to read them.

  --addr2line  default $DEVKITPRO/devkitA64/bin/aarch64-none-elf-addr2line (DEVKITPRO defaults to /opt/devkitpro)

Exit 0; 1 when the log has no picture; 2 when the log, the ELF or addr2line cannot be read.
"""
import argparse
import os
import re
import subprocess
import sys

HEAD_RE = re.compile(r"nx: perf: freeze (?:play|load) \d+ of \d+ at .*")
OTHER_RE = re.compile(r"nx: perf: (?:freeze watcher: |freeze: ).*")
THREAD_RE = re.compile(r"nx: perf: freeze thread (?P<who>\S+ id \d+) entry \+(?P<entry>0x[0-9a-f]+): "
                       r"(?:(?P<off>not running)|pc (?P<pc>\S+) lr (?P<lr>\S+) sp \S+ fp \S+ from(?P<ret>(?: \S+)*))\s*$")


def pictures(lines):
    """[(head line, [thread dict])], and the watcher's other lines"""
    out, other = [], []
    for line in lines:
        m = HEAD_RE.search(line)
        if m:
            out.append((m.group(0).rstrip(), []))
            continue
        m = THREAD_RE.search(line)
        if m and out:
            out[-1][1].append({"who": m.group("who"), "entry": m.group("entry"), "running": not m.group("off"), "pc": m.group("pc"),
                               "lr": m.group("lr"), "ret": (m.group("ret") or "").split()})
            continue
        m = OTHER_RE.search(line)
        if m:
            other.append(m.group(0).rstrip())
    return out, other


def offset(text, back):
    """the ELF address to look up for "+0x..." (back: a return address, so the call before it), None for one outside the program"""
    if not text or not text.startswith("+"):
        return None
    return max(int(text[1:], 16) - (4 if back else 0), 0)


def frames(t):
    """(label, address text, is a return address), innermost first. lr is shown only when the chain does not begin with it."""
    out = [("at", t["pc"], False)]
    if t["lr"] not in t["ret"][:2]:
        out.append(("lr", t["lr"], True))
    return out + [("from", r, True) for r in t["ret"]]


def names(elf, addr2line, wanted):
    """{address: "function (file:line)"} by one addr2line run"""
    wanted = sorted(wanted)
    if not wanted:
        return {}
    r = subprocess.run([addr2line, "-f", "-C", "-e", elf], input="\n".join(hex(a) for a in wanted) + "\n", capture_output=True, text=True,
                       check=True)
    rows = r.stdout.splitlines()
    if len(rows) != 2 * len(wanted):
        raise ValueError(f"addr2line gave {len(rows)} lines for {len(wanted)} addresses")
    return {a: f"{rows[2 * i]} ({os.path.basename(rows[2 * i + 1])})" for i, a in enumerate(wanted)}


def report(pics, other, look):
    """look: {address: name}"""
    out = list(other)
    for head, threads in pics:
        out += ["", head]
        for t in threads:
            entry = look.get(int(t["entry"], 16), "") if t["entry"] != "0x0" else ""
            out.append(f"  {t['who']}" + (f", began in {entry}" if entry else "") + ("" if t["running"] else ": not running"))
            if not t["running"]:
                continue
            for label, text, back in frames(t):
                a = offset(text, back)
                out.append(f"    {label:4} {text:<12} {look.get(a, '') if a is not None else 'outside the program'}".rstrip())
    return "\n".join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("log")
    ap.add_argument("elf")
    ap.add_argument("--addr2line", default=os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"),
                                                        "devkitA64/bin/aarch64-none-elf-addr2line"))
    a = ap.parse_args(argv)
    try:
        with open(a.log, encoding="utf-8", errors="replace") as f:
            pics, other = pictures(f)
        wanted = {int(t["entry"], 16) for _, ts in pics for t in ts if t["entry"] != "0x0"}
        wanted |= {offset(text, back) for _, ts in pics for t in ts if t["running"] for _, text, back in frames(t)} - {None}
        if not os.path.isfile(a.elf):
            raise OSError(f"{a.elf}: no such file")
        look = names(a.elf, a.addr2line, wanted)
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print(f"freeze_names: {e}", file=sys.stderr)
        return 2
    print(report(pics, other, look))
    if not pics:
        print("freeze_names: no picture in this log", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
