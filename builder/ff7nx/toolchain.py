"""The builder's second input check: the bundled LLVM (spec 6.2, 9: the release builder is LLVM-only). clang compiles
the game code and ld.lld links it; neither needs devkitPro or any environment. The kit's TOOLCHAIN names the LLVM it
was made for; another version is a warning, never a refusal (this builder has one toolchain).

The LLVM folder is looked for in this order: --llvm DIR, $FF7NX_LLVM, then the package's llvm/ (frozen.app_dir). One
named by --llvm or $FF7NX_LLVM is the one used: when it lacks clang that is an error, not a reason to look further. It
holds bin/clang and bin/ld.lld (.exe on Windows), and clang's built-in headers in lib/clang/<major>/include
(tools/nx/fetch_llvm.py unpacks just these). bin/ld.lld may be Arm's GNU ld instead (the fallback linker, spec 9): its
--version says which.

A frozen app's messages name no repo path (a player has no repo): where a source run points at fetch_llvm.py, the
package's says its llvm/ folder is missing or incomplete, to unzip the whole package again.
"""
import errno
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from typing import Mapping, Optional

from . import frozen

ENV = "FF7NX_LLVM"
QUARANTINE_HINT = ('macOS blocked it (a download from the internet, not notarised). Clear the quarantine on the '
                   'package folder, then run the builder again: xattr -dr com.apple.quarantine "{folder}"')
# a SIGKILL in the middle of the compile: a quarantine is possible, memory pressure likelier
MIDRUN_HINT = ('macOS may have blocked it, or the system ran short of memory (try fewer --jobs). If macOS blocked it '
               '(a download from the internet, not notarised), clear the quarantine on the package folder, then run '
               'the builder again: xattr -dr com.apple.quarantine "{folder}"')
# the frozen app's words for the two: a player reads them in the window, and has no use for a command
PLAYER_QUARANTINE_HINT = ("macOS stopped the compiler. Open System Settings > Privacy & Security, allow it there, then "
                          "press Build again.")
PLAYER_MIDRUN_HINT = ("The system stopped the compiler: it may have run short of memory. Close other programs and "
                      "press Build again.")
SIGKILL = 9   # -SIGKILL: a tool the system killed (macOS's Gatekeeper, memory pressure), when not the builder


class ToolchainError(Exception):
    """The LLVM cannot be used (or the lift's Python lacks a package); the message says why and what to do."""


class Blocked(Exception):
    """Mixed into the error of a tool that is there, but that the system refused to run, or killed. hint: what a player
    is told of it (blocked_hint), without the rest of the message, which is the log's."""

    def __init__(self, message, hint=""):
        super().__init__(message)
        self.hint = hint


class ToolBlocked(Blocked, ToolchainError):
    """The LLVM's version check was blocked."""


@dataclass
class Toolchain:
    clang: str
    ld: str
    ld_flavour: str     # "lld", or "gnu" (Arm's GNU ld as bin/ld.lld: the fallback linker)
    llvm_version: str   # clang's, e.g. "23.1.5"
    llvm_dir: str


def app_dir() -> str:
    """The folder whose llvm/ is the package's LLVM (frozen.app_dir)."""
    return frozen.app_dir()


FETCH_HINT = "tools/nx/fetch_llvm.py fetches it"   # a source run's: never shown by the frozen app (no repo)
PACKAGE_HINT = "the package's llvm/ folder is missing or incomplete: unzip the whole package again"
OWN_LLVM_HINT = "or leave --llvm and $FF7NX_LLVM out to use the package's own llvm/"


def _exe(name):
    return name + (".exe" if sys.platform == "win32" else "")


def package_dir(tc: Toolchain) -> str:
    """The folder that the tool belongs to: the package's own (files/, on macOS Contents/Resources in the app; from
    source the repo) when the LLVM is its llvm/, else the LLVM folder itself."""
    app = os.path.abspath(app_dir())
    return app if os.path.abspath(tc.llvm_dir).startswith(app + os.sep) else tc.llvm_dir


def _hint(midrun, folder):
    if frozen.is_frozen():
        return PLAYER_MIDRUN_HINT if midrun else PLAYER_QUARANTINE_HINT
    return (MIDRUN_HINT if midrun else QUARANTINE_HINT).format(folder=folder)


def blocked(what: str, code: Optional[int], err: Optional[OSError], folder: str, midrun: bool = False) -> str:
    """Why a tool did not run: "<what> could not be run (...)" or "<what> was killed by signal N", with what to do about
    macOS's quarantine on its own line where that may be the cause (SIGKILL or EPERM on macOS). midrun: the tool was
    killed during a long run (the compile), where memory pressure is the likelier cause of a SIGKILL."""
    msg = (f"{what} could not be run ({err.strerror or err})" if err is not None
           else f"{what} was killed by signal {-code}")
    if sys.platform == "darwin" and isinstance(err, PermissionError):
        msg += "\n" + _hint(False, folder)
    elif sys.platform == "darwin" and code == -SIGKILL:
        msg += "\n" + _hint(midrun, folder)
    return msg


def blocked_hint(what: str, code: Optional[int], err: Optional[OSError], folder: str, midrun: bool = False) -> str:
    """The part of blocked()'s text that says what to do: its hint. Where it has none (not on macOS), that a kill may
    come from a lack of memory, or why the tool could not be run."""
    first, *hint = blocked(what, code, err, folder, midrun).splitlines()
    return hint[0] if hint else PLAYER_MIDRUN_HINT if err is None else first


def _version(cmd, folder):
    """(the first line of `cmd --version`, all of its output); ToolchainError when it does not run: ToolBlocked, unless
    the file is no program (ENOEXEC; Windows' error 193 is the same) or it broke off by itself (a missing library)."""
    try:
        r = subprocess.run([cmd, "--version"], stdin=subprocess.DEVNULL, capture_output=True, text=True,
                           errors="replace")
    except OSError as e:
        if e.errno in (errno.ENOEXEC, errno.ENOENT):
            raise ToolchainError(blocked(cmd, None, e, folder)) from None
        raise ToolBlocked(blocked(cmd, None, e, folder), blocked_hint(cmd, None, e, folder)) from None
    if r.returncode == -SIGKILL:
        raise ToolBlocked(blocked(cmd, r.returncode, None, folder), blocked_hint(cmd, r.returncode, None, folder))
    if r.returncode < 0:
        raise ToolchainError(blocked(cmd, r.returncode, None, folder))
    if r.returncode != 0:
        raise ToolchainError(f"{cmd} --version failed (exit {r.returncode}): {(r.stderr or r.stdout).strip()[-300:]}")
    return r.stdout


def find_toolchain(env: Mapping[str, str], llvm_dir: Optional[str] = None) -> Toolchain:
    """The LLVM to build with: --llvm DIR, else $FF7NX_LLVM, else <app_dir()>/llvm. ToolchainError names what was
    looked for."""
    clang_rel = os.path.join("bin", _exe("clang"))
    default = os.path.join(app_dir(), "llvm")
    if llvm_dir:
        where, d = f"--llvm {llvm_dir}", llvm_dir
    elif env.get(ENV):
        where, d = f"${ENV} ({env[ENV]})", env[ENV]
    elif os.path.isfile(os.path.join(default, clang_rel)):
        where, d = default, default
    else:
        if frozen.is_frozen():
            raise ToolchainError(f"LLVM (clang and ld.lld) was not found: --llvm was not given, ${ENV} is not set, "
                                 f"and {default} has no {clang_rel}: {PACKAGE_HINT}")
        raise ToolchainError(f"LLVM (clang and ld.lld) was not found: --llvm was not given, ${ENV} is not set, and "
                             f"{default} has no {clang_rel}. The builder's package holds it in llvm/ beside the "
                             f"builder: unzip the whole package, or give --llvm DIR ({FETCH_HINT})")
    # the frozen app's word on a folder that is not a whole LLVM: the package's llvm/, or the player's own
    frozen_hint = (PACKAGE_HINT if where == default else
                   f"give --llvm the folder that holds bin/{_exe('clang')} and bin/{_exe('ld.lld')}, {OWN_LLVM_HINT}")
    d = os.path.abspath(d)
    clang, ld = os.path.join(d, clang_rel), os.path.join(d, "bin", _exe("ld.lld"))
    missing = [p for p in (clang, ld) if not os.path.isfile(p)]
    if missing:
        raise ToolchainError(f"the LLVM at {where} lacks {' and '.join(missing)}: "
                             + (f"give --llvm the folder that holds bin/{_exe('clang')} and bin/{_exe('ld.lld')} "
                                f"({FETCH_HINT})" if not frozen.is_frozen() else frozen_hint))
    tc = Toolchain(clang=clang, ld=ld, ld_flavour="", llvm_version="", llvm_dir=d)
    folder = package_dir(tc)
    out = _version(clang, folder)
    m = re.search(r"clang version (\d+)\.(\d+)\.(\d+)", out)
    if not m:
        raise ToolchainError(f"{clang} --version did not say its version: {out.strip()[:200]!r}")
    tc.llvm_version = ".".join(m.groups())
    headers = os.path.join(d, "lib", "clang", m.group(1), "include")
    if not os.path.isfile(os.path.join(headers, "stddef.h")):
        raise ToolchainError(f"the LLVM at {where} lacks clang's built-in headers "
                             f"(lib/clang/{m.group(1)}/include/stddef.h): "
                             + ("unzip the whole package, or fetch the LLVM again (tools/nx/fetch_llvm.py)"
                                if not frozen.is_frozen() else frozen_hint))
    out = _version(ld, folder)
    if out.startswith("LLD ") or "compatible with GNU linkers" in out:
        tc.ld_flavour = "lld"
    elif out.startswith("GNU ld"):
        tc.ld_flavour = "gnu"
    else:
        raise ToolchainError(f"{ld} is neither LLD nor GNU ld: its --version says {out.strip()[:200]!r}")
    return tc


def compare(tc: Toolchain, kit_toolchain: dict) -> list:
    """The kit's TOOLCHAIN against this LLVM: the warnings (never raises: one toolchain, so a version mismatch is
    built anyway and said)."""
    warnings = []
    want = kit_toolchain.get("llvm")
    if want and want != tc.llvm_version:
        warnings.append(f"the kit was made for LLVM {want}, and this is LLVM {tc.llvm_version}: the game code may "
                        "compile differently from what was tested. Use the builder package the kit came with")
    if tc.ld_flavour == "gnu":
        warnings.append(f"{tc.ld} is GNU ld (the fallback linker), not ld.lld")
    return warnings
