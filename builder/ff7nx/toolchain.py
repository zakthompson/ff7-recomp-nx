"""The builder's second input check: the player's devkitPro (ruling M4a-R12). The kit vendors no devkitPro
libraries; its TOOLCHAIN pins the GCC version and the SHA-256 of the libraries and switch.specs."""
import os
import subprocess
from dataclasses import dataclass
from typing import Mapping

from .util import sha256_file


DEFAULT_DEVKITPRO = "/opt/devkitpro"
PREFIX = "aarch64-none-elf-"


class ToolchainError(Exception):
    """The player's devkitPro cannot be used; the message says why and what to do."""


@dataclass
class Toolchain:
    devkitpro: str
    gcc: str
    gxx: str
    objcopy: str
    strip: str
    nacptool: str
    elf2nro: str
    gcc_version: str
    defaulted: bool = False   # $DEVKITPRO was unset, so DEFAULT_DEVKITPRO was used (the CLI prints it)


def tool_env(tc: Toolchain) -> dict:
    """The environment for every devkitPro tool the builder runs: this process's, with DEVKITPRO set to the
    toolchain's (libounce's switch.specs reads it: without it the link fails, and $DEVKITPRO may be unset, the
    default /opt/devkitpro used)."""
    return dict(os.environ, DEVKITPRO=tc.devkitpro)


def find_toolchain(env: Mapping[str, str]) -> Toolchain:
    dkp = env.get("DEVKITPRO") or ""
    defaulted = not dkp
    if defaulted:
        dkp = DEFAULT_DEVKITPRO
    how = f"$DEVKITPRO is not set, so {DEFAULT_DEVKITPRO} was tried" if defaulted else "from $DEVKITPRO"
    if not os.path.isdir(dkp):
        raise ToolchainError(f"devkitPro was not found at {dkp} ({how}). Install devkitPro "
                             "(https://devkitpro.org/wiki/Getting_Started), then: dkp-pacman -S devkitA64 libounce "
                             "ouncevk switch-zlib switch-curl switch-tools")
    a64 = os.path.join(dkp, "devkitA64", "bin")
    tools = os.path.join(dkp, "tools", "bin")
    paths = dict(gcc=os.path.join(a64, PREFIX + "gcc"), gxx=os.path.join(a64, PREFIX + "g++"),
                 objcopy=os.path.join(a64, PREFIX + "objcopy"), strip=os.path.join(a64, PREFIX + "strip"),
                 nacptool=os.path.join(tools, "nacptool"), elf2nro=os.path.join(tools, "elf2nro"))
    missing = [p for p in paths.values() if not os.path.isfile(p)]
    if missing:
        raise ToolchainError(f"devkitPro at {dkp} ({how}) lacks: {', '.join(missing)}. "
                             "Install them: dkp-pacman -S devkitA64 switch-tools")
    try:
        r = subprocess.run([paths["gcc"], "-dumpfullversion"], capture_output=True, text=True,
                           env=dict(os.environ, DEVKITPRO=dkp))
    except OSError as e:
        raise ToolchainError(f"{paths['gcc']} could not be run ({e.strerror}). Reinstall it: dkp-pacman -S devkitA64"
                             ) from None
    if r.returncode != 0 or not r.stdout.strip():
        raise ToolchainError(f"{paths['gcc']} -dumpfullversion failed: {r.stderr.strip()}")
    return Toolchain(devkitpro=dkp, gcc_version=r.stdout.strip(), defaulted=defaulted, **paths)


def compare(tc: Toolchain, kit_toolchain: dict, allow_mismatch: bool) -> list:
    """The kit's TOOLCHAIN against this machine's: raises ToolchainError on a GCC mismatch unless allow_mismatch
    (the warning then says so); returns the warnings (a GCC mismatch allowed, a library whose hash differs)."""
    warnings = []
    want = kit_toolchain["gcc"]
    if tc.gcc_version != want:
        msg = (f"this machine's GCC is {tc.gcc_version}, but the kit was built with GCC {want}. "
               f"Install devkitA64 with GCC {want} (dkp-pacman), or pass --allow-toolchain-mismatch")
        if not allow_mismatch:
            raise ToolchainError(msg)
        warnings.append(f"GCC mismatch allowed: {msg}")
    for rel, sha in sorted(kit_toolchain["sha256"].items()):
        p = os.path.join(tc.devkitpro, rel)
        if not os.path.isfile(p):
            warnings.append(f"{rel} is missing from {tc.devkitpro}; the kit was linked against it "
                            f"(dkp-pacman -S {' '.join(kit_toolchain.get('packages', []))})")
            continue
        try:
            got = sha256_file(p)
        except OSError as e:
            raise ToolchainError(f"{p} could not be read ({e.strerror}); the game links against it. Make it readable "
                                 f"or reinstall it (dkp-pacman -S {' '.join(kit_toolchain.get('packages', []))})"
                                 ) from None
        if got != sha:
            warnings.append(f"{rel} differs from the kit's copy (SHA-256 {got[:12]} instead of "
                            f"{sha[:12]}): the build may not link or run the same")
    return warnings
