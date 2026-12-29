"""The game NRO: the guest objects linked by ld.lld with the kit's runtime block through link/final.args (the objects
reach the link through a response file in its @GUEST_RSP@ slot, never an archive: M4a-R11), then the NRO written in
Python (nro.py: byte for byte elf2nro's) with the kit's prebuilt NACP, its romfs image when it has one and its icon.
No devkitPro tool runs: the .text hash comes from elf.py too.

The final link adds nothing to the kit's final.args: in particular no --wrap (the block's own references were wrapped
when the kit was made; spec 6.2). A game object referencing a wrapped name (link/WRAPPED) would bypass its wrapper,
so it is refused before the link runs.

link_nro writes into out_dir: guest.rsp, ff7-recomp-nx.elf and .map (kept: crash addresses resolve against them) and
ff7-recomp-nx.nro. A relink that gives the same NRO bytes keeps the old file (and its time), so staging and FTP see it
unchanged.
"""
import filecmp
import os
import subprocess
import time
from dataclasses import dataclass

from . import kitformat as kf
from .elf import ElfError, read_elf, text_sha256
from .kit import ICON, link_cmd
from .nro import NroError, write_nro
from .toolchain import SIGKILL, Blocked, blocked_hint, package_dir
from .util import tail

BASE = "ff7-recomp-nx"


class LinkError(Exception):
    """The link or a step around it failed; the message says which (with the linker's last lines)."""


class LinkerBlocked(Blocked, LinkError):
    """The system refused to run the linker, or killed it."""


@dataclass
class LinkReport:
    elf: str
    nro: str
    text_sha256: str
    seconds: float
    changed: bool = True   # False: the NRO's bytes are the previous build's (the old file was kept)


def _quote(path):
    return '"' + path.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_rsp(objs: list, path: str):
    """One object per line, double-quoted, with \\ and " escaped: GCC's @file rule (libiberty buildargv), and LLVM's
    GNU/POSIX tokenizer's (ld.lld --rsp-quoting=posix). UTF-8."""
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for o in objs:
            f.write(_quote(o) + "\n")


def check_wrapped_refs(objs: list, wrapped) -> None:
    """LinkError when a game object's undefined symbols include a name the runtime block wraps."""
    bad = []
    for o in objs:
        try:
            names = {s.name for s in read_elf(o).symbols() if s.shndx == 0 and s.name}
        except ElfError as e:
            raise LinkError(f"a game object could not be read: {e}") from None
        hit = sorted(names & wrapped)
        if hit:
            bad.append(f"{os.path.basename(o)} ({', '.join(hit)})")
    if bad:
        raise LinkError(f"game objects call names the runtime wraps (the kit's {kf.WRAPPED}): {'; '.join(bad[:8])}"
                        f"{'; ...' if len(bad) > 8 else ''}. The final link does not wrap, so these calls would skip "
                        "the wrapper: this lift does not match the kit. Build with the kit and builder of one release")


def link_nro(kit, tc, objs, out_dir) -> LinkReport:
    t0 = time.time()
    check_wrapped_refs(objs, kit.wrapped)
    os.makedirs(out_dir, exist_ok=True)
    base = os.path.join(os.path.abspath(out_dir), BASE)
    rsp = os.path.join(os.path.abspath(out_dir), "guest.rsp")
    elf, nro = base + ".elf", base + ".nro"
    write_rsp(objs, rsp)
    for p in (elf, base + ".map"):   # a failed link leaves no ELF from an earlier one
        if os.path.lexists(p):
            os.unlink(p)
    cmd = link_cmd(kit, tc, rsp, base)
    try:
        r = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           errors="replace")
    except OSError as e:
        raise LinkerBlocked(f"the link: {cmd[0]} could not be run: {e.strerror}",
                            blocked_hint(cmd[0], None, e, package_dir(tc))) from None
    if r.returncode != 0:
        n, lines = tail(r.stdout)
        how = f"signal {-r.returncode}" if r.returncode < 0 else f"exit {r.returncode}"
        message = f"the link failed ({how}); its last {n} lines:\n{lines}"
        if r.returncode == -SIGKILL:
            raise LinkerBlocked(message, blocked_hint(cmd[0], r.returncode, None, package_dir(tc), midrun=True))
        raise LinkError(message)
    if not os.path.isfile(elf):
        raise LinkError(f"the link wrote no {elf}")
    romfs = os.path.join(kit.root, *kf.NRO_ROMFS.split("/"))   # the launcher's romfs: a stub-launcher kit has none
    try:
        write_nro(elf, nro + ".tmp", os.path.join(kit.root, *ICON.split("/")),
                  os.path.join(kit.root, *kf.NRO_NACP.split("/")), romfs if os.path.isfile(romfs) else None)
        sha = text_sha256(elf)
    except (NroError, ElfError) as e:
        if os.path.lexists(nro + ".tmp"):
            os.unlink(nro + ".tmp")
        raise LinkError(f"the NRO could not be written: {e}") from None
    changed = not (os.path.isfile(nro) and filecmp.cmp(nro, nro + ".tmp", shallow=False))
    if changed:
        os.replace(nro + ".tmp", nro)
    else:
        os.unlink(nro + ".tmp")
    return LinkReport(elf=elf, nro=nro, text_sha256=sha, seconds=time.time() - t0, changed=changed)
