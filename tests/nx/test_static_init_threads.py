#!/usr/bin/env python3
"""test_static_init_threads.py - no static initialiser in the game NRO starts a thread.

Everything in .init_array runs before main (__libc_init_array) in BOTH modes, launcher and game. A thread started
there is never stopped in game mode, so its exit falls to svcExitProcess (Q-M4b-3 try 2b: borealis'
`ThreadPool::_global = new ThreadPool(...)` started 3 threads in game mode; patches/borealis/nx-0001 makes the pool
lazy).

The check walks the direct call graph from every .init_array entry through the ELF's code. It follows AArch64
BL and B instructions to the function symbol that holds the target, and resolves linker veneers (`__X_veneer` -> X).
The walk stops at the error and exit paths (STOP below). It fails if any path reaches a thread start: std::thread::_M_start_thread, threadCreate, pthread_create (their
--wrap and __real forms included) or SDL_CreateThread*. Indirect calls (BLR: virtual calls, std::function) are not
followed, so a thread started only through one is not seen.

usage: python3 -I tests/nx/test_static_init_threads.py [ELF] [--nm NM]
  ELF defaults to build/nx-game/ff7-recomp-nx.elf; NM to $DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm.
Exit 0: none found; 1: a path found (printed); 2: the ELF or nm could not be read.
"""
import bisect
import os
import re
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
THREAD_START = re.compile(r"(_M_start_thread|(^|_)threadCreate$|(^|_)pthread_create$|SDL_CreateThread)")
# not walked into: the error and exit paths (unwinding, throws, abort, exit, terminate). A static initialiser reaches
# them only when it fails, and the process then ends; nx_exit.c's exit path starts no thread of its own but reaches
# much of the program through its teardown, which would make every initialiser look guilty.
STOP = re.compile(r"(^_Unwind_|^__cxa_(throw|rethrow|bad_|pure_virtual|deleted_virtual|call_unexpected)"
                  r"|^_ZSt\d+__throw_|^_ZSt9terminatev$|^_ZN10__cxxabiv1|^(__wrap_|__real_)?(abort|exit|_exit|_Exit)$"
                  r"|^__assert_func$|^__stack_chk_fail$)")


def die(msg):
    print(f"test_static_init_threads: {msg}")
    sys.exit(2)


def read_elf(path):
    """(PT_LOAD segments as (vaddr, offset, filesz), .init_array (vaddr, size)) of a little-endian ELF64."""
    with open(path, "rb") as f:
        data = f.read(64)
        if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
            die(f"{path}: not a little-endian ELF64")
        e_phoff, e_shoff = struct.unpack_from("<QQ", data, 0x20)
        e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", data, 0x36)
        loads = []
        for i in range(e_phnum):
            f.seek(e_phoff + i * e_phentsize)
            p_type, _flags, p_offset, p_vaddr, _paddr, p_filesz = struct.unpack("<IIQQQQ", f.read(40))
            if p_type == 1:
                loads.append((p_vaddr, p_offset, p_filesz))
        sections = []
        for i in range(e_shnum):
            f.seek(e_shoff + i * e_shentsize)
            sh_name, sh_type, _flags, sh_addr, sh_offset, sh_size = struct.unpack("<IIQQQQ", f.read(40))
            sections.append((sh_name, sh_type, sh_addr, sh_offset, sh_size))
        strtab = sections[e_shstrndx]
        f.seek(strtab[3])
        names = f.read(strtab[4])
    init = None
    for sh_name, sh_type, sh_addr, sh_offset, sh_size in sections:
        name = names[sh_name:names.index(b"\0", sh_name)].decode()
        if name == ".init_array" or sh_type == 14:   # SHT_INIT_ARRAY
            init = (sh_addr, sh_size)
    if init is None:
        die(f"{path}: no .init_array")
    return loads, init


class Image:
    def __init__(self, path, loads):
        self.f = open(path, "rb")
        self.loads = loads

    def read(self, vaddr, size):
        for base, off, filesz in self.loads:
            if base <= vaddr and vaddr + size <= base + filesz:
                self.f.seek(off + vaddr - base)
                return self.f.read(size)
        return None


def main():
    args = sys.argv[1:]
    nm = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64/bin/aarch64-none-elf-nm")
    if "--nm" in args:
        i = args.index("--nm")
        nm = args[i + 1]
        del args[i:i + 2]
    elf = args[0] if args else os.path.join(ROOT, "build/nx-game/ff7-recomp-nx.elf")
    if not os.path.isfile(elf):
        die(f"no ELF at {elf} (build it: tools/nx/build_switch2.sh --game)")

    loads, (init_addr, init_size) = read_elf(elf)
    img = Image(elf, loads)

    try:
        out = subprocess.run([nm, "-S", "--defined-only", elf], check=True, capture_output=True, text=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        die(f"{nm} failed: {e}")
    funcs = {}        # start -> (size, name): code symbols with a size
    by_name = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) != 4 or parts[2] not in "tTwW":
            continue
        start, size, name = int(parts[0], 16), int(parts[1], 16), parts[3]
        if size and (start not in funcs or funcs[start][1].startswith("$")):
            funcs[start] = (size, name)
        by_name.setdefault(name, start)
    starts = sorted(funcs)

    def holder(addr):
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and addr < starts[i] + funcs[starts[i]][0]:
            return starts[i]
        return None

    raw = img.read(init_addr, init_size)
    if raw is None:
        die(".init_array is not in a loaded segment")
    roots = [a for a in struct.unpack("<%dQ" % (len(raw) // 8), raw) if a]

    parent = {}
    queue = []
    for r in roots:
        h = holder(r)
        if h is not None and h not in parent:
            parent[h] = None
            queue.append(h)
    found = []
    while queue:
        fn = queue.pop()
        size, name = funcs[fn]
        if THREAD_START.search(name):
            found.append(fn)
            continue
        if STOP.search(name):
            continue
        code = img.read(fn, size & ~3)
        if code is None:
            continue
        for k, (insn,) in enumerate(struct.iter_unpack("<I", code)):
            op = insn & 0xFC000000
            if op not in (0x94000000, 0x14000000):   # BL, B
                continue
            imm = insn & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            target = fn + 4 * k + 4 * imm
            if fn <= target < fn + size:
                continue
            h = holder(target)
            if h is None:
                continue
            m = re.match(r"^__(.+)_veneer$", funcs[h][1])
            if m and m.group(1) in by_name and by_name[m.group(1)] in funcs:
                h = by_name[m.group(1)]
            if h not in parent:
                parent[h] = fn
                queue.append(h)

    print(f"test_static_init_threads: {len(roots)} .init_array entries, {len(parent)} functions reached")
    if not found:
        print("test_static_init_threads: no static initialiser reaches a thread start")
        return 0
    for fn in found:
        chain = []
        while fn is not None:
            chain.append(funcs[fn][1])
            fn = parent[fn]
        print("FAIL: a static initialiser starts a thread before main:")
        for depth, name in enumerate(reversed(chain)):
            print("  " + "  " * depth + name)
    return 1


if __name__ == "__main__":
    sys.exit(main())
