#!/usr/bin/env python3
"""A stand-in devkitPro for the builder tests (no compiler runs): fakecc.py <tool> <args...>.

Every call appends [tool, args...] as one JSON line to $FAKECC_LOG (the side file). `-dumpfullversion` prints
$FAKECC_VERSION. Every other call needs $DEVKITPRO to be this fake devkitPro ($FAKECC_DKP), as libounce's switch.specs
does (getenv: "environment variable 'DEVKITPRO' not defined"); the value each call saw goes to $FAKECC_LOG.env. gcc copies its -c input to its -o output and exits 1 when the source holds `#error` (30 lines of
noise first, so the builder's 20-line tail is visible); g++ (the link) concatenates the objects its @response file
names (GCC's quoting, which shlex's POSIX mode reads) into -o and writes the -Wl,-Map= file; objcopy copies its input
to its output; nacptool writes its --create fields; elf2nro copies the ELF to the NRO.
"""
import json
import os
import shlex
import shutil
import sys


def main():
    tool, args = sys.argv[1], sys.argv[2:]
    log = os.environ.get("FAKECC_LOG")
    if log:
        with open(log, "a", encoding="utf-8") as f:
            f.write(json.dumps([tool] + args) + "\n")
    if args == ["-dumpfullversion"]:
        print(os.environ.get("FAKECC_VERSION", "16.1.0"))
        return 0
    dkp = os.environ.get("DEVKITPRO")
    if log:
        with open(log + ".env", "a", encoding="utf-8") as f:
            f.write(json.dumps([tool, dkp]) + "\n")
    if not dkp:
        print(f"aarch64-none-elf-{tool}: fatal error: environment variable 'DEVKITPRO' not defined", file=sys.stderr)
        return 1
    if os.environ.get("FAKECC_DKP") and dkp != os.environ["FAKECC_DKP"]:
        print(f"fakecc: DEVKITPRO is {dkp}, not this devkitPro {os.environ['FAKECC_DKP']}", file=sys.stderr)
        return 1
    if tool == "gcc":
        src, out = args[args.index("-c") + 1], args[args.index("-o") + 1]
        with open(src, "rb") as f:
            text = f.read()
        if b"#error" in text:
            for i in range(30):
                print(f"{src}:{i + 1}: note: noise line {i}", file=sys.stderr)
            print(f"{src}:3:2: error: #error the lifted code is refused", file=sys.stderr)
            return 1
        shutil.copyfile(src, out)
        return 0
    if tool == "g++":
        out = args[args.index("-o") + 1]
        rsp = next(a[1:] for a in args if a.startswith("@"))
        with open(rsp, encoding="utf-8") as f:
            objs = shlex.split(f.read(), posix=True)
        with open(out, "wb") as w:
            for o in objs:
                with open(o, "rb") as f:
                    w.write(f.read())
        for a in args:
            if a.startswith("-Wl,-Map="):
                with open(a[len("-Wl,-Map="):], "w", encoding="utf-8") as f:
                    f.write("\n".join(objs) + "\n")
        return 0
    if tool == "objcopy":
        shutil.copyfile(args[-2], args[-1])
        return 0
    if tool == "nacptool":
        assert args[0] == "--create", args
        with open(args[4], "w", encoding="utf-8") as f:
            json.dump(args[1:4], f)
        return 0
    if tool == "elf2nro":
        shutil.copyfile(args[0], args[1])
        return 0
    print(f"fakecc: unknown tool {tool}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
