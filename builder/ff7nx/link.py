"""The game NRO: the guest objects linked with the kit's rt/ through link.args (the objects reach the link through a
response file in its @GUEST_RSP@ slot, never an archive: M4a-R11), then the NACP and the NRO, as src/nx/CMakeLists.txt
makes them (nx_generate_nacp, nx_create_nro with the kit's icon).

link_nro writes into out_dir: guest.rsp, ff7-recomp-nx.elf and .map (kept: crash addresses resolve against them),
ff7-recomp-nx.nacp and ff7-recomp-nx.nro. A relink that gives the same NRO bytes keeps the old file (and its time), so
staging and FTP see it unchanged.
"""
import filecmp
import hashlib
import os
import subprocess
import time
from dataclasses import dataclass

from .kit import link_cmd

BASE = "ff7-recomp-nx"
TAIL = 20


class LinkError(Exception):
    """The link or a step after it failed; the message holds the tool's last lines."""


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
    """One object per line, double-quoted, with \\ and " escaped: GCC's @file rule (libiberty buildargv)."""
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for o in objs:
            f.write(_quote(o) + "\n")


def _run(cmd, what):
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    except OSError as e:
        raise LinkError(f"{what}: {cmd[0]} could not be run: {e.strerror}") from None
    if r.returncode != 0:
        tail = r.stdout.rstrip("\n").splitlines()[-TAIL:]
        raise LinkError(f"{what} failed (exit {r.returncode}); its last {len(tail)} lines:\n"
                        + "\n".join("  | " + line for line in tail))
    return r.stdout


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def link_nro(kit, tc, objs, out_dir) -> LinkReport:
    t0 = time.time()
    os.makedirs(out_dir, exist_ok=True)
    base = os.path.join(os.path.abspath(out_dir), BASE)
    rsp = os.path.join(os.path.abspath(out_dir), "guest.rsp")
    elf, nacp, nro = base + ".elf", base + ".nacp", base + ".nro"
    write_rsp(objs, rsp)
    for p in (elf, base + ".map"):   # a failed link leaves no ELF from an earlier one
        if os.path.lexists(p):
            os.unlink(p)
    _run(link_cmd(kit, tc, rsp, base), "the link")
    if not os.path.isfile(elf):
        raise LinkError(f"the link wrote no {elf}")
    _run([tc.nacptool, "--create", kit.nacp["name"], kit.nacp["author"], kit.nacp_version, nacp], "nacptool")
    _run([tc.elf2nro, elf, nro + ".tmp", f"--icon={os.path.join(kit.root, 'sd', 'icon.jpg')}", f"--nacp={nacp}"],
         "elf2nro")
    changed = not (os.path.isfile(nro) and filecmp.cmp(nro, nro + ".tmp", shallow=False))
    if changed:
        os.replace(nro + ".tmp", nro)
    else:
        os.unlink(nro + ".tmp")
    text = base + ".text.bin"
    try:
        _run([tc.objcopy, "-O", "binary", "--only-section=.text", elf, text], "objcopy .text")
        if not os.path.getsize(text):
            raise LinkError(f"{elf} has no .text")
        sha = _sha256(text)
    finally:
        if os.path.lexists(text):
            os.unlink(text)
    return LinkReport(elf=elf, nro=nro, text_sha256=sha, seconds=time.time() - t0, changed=changed)
