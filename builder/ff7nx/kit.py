"""Opening the engine kit (kitformat.py has its layout) and making its compile and link commands for this machine.

A kit zip is unpacked once, to <work>/kit/<VERSION>/ (again only when the folder there holds another kit's
MANIFEST.sha256: a kit rebuilt under the same version); a kit folder is used in place. Every open checks every file
MANIFEST.sha256 lists, so a damaged download or a changed file is refused before anything is built with it.
"""
import json
import os
import re
import shutil
import zipfile
import zlib
from dataclasses import dataclass, field

from . import kitformat as kf
from .kitformat import DEVKITPRO, GEN, GUEST_RSP, KIT, KitError, OUT, TOKENS  # noqa: F401  (re-exported)
from .util import sha256_file

_TOKEN = re.compile(r"@[A-Z][A-Z0-9_]*@")
# the debug-info flags dropped from the guest compile without --guest-debug: -g, -g0..3, -ggdb[N], -gdwarf[-N],
# -gsplit-dwarf, -gline-tables-only, -gz[=type], -gcolumn-info, -gno-column-info, -gbtf, -gctf[N]
_DEBUG = re.compile(r"-g(?:gdb|dwarf(?:-[2-5])?|split-dwarf|line-tables-only|z(?:=[a-z-]+)?|(?:no-)?column-info"
                    r"|btf|ctf)?[0-3]?")
DAMAGED = "the kit is damaged; download it again"
# the tokens each template may use: what compile_cmd and link_cmd map
COMPILE_TOKENS = frozenset((KIT, GEN, DEVKITPRO))
LINK_TOKENS = frozenset((KIT, DEVKITPRO, GUEST_RSP, OUT))


@dataclass
class Kit:
    root: str
    version: str
    nacp_version: str
    liftversion: str
    compileversion: str
    toolchain: dict
    nacp: dict
    compile_args: list = field(default_factory=list)   # compile.args, the tokens left in
    link_args: list = field(default_factory=list)      # link.args, the tokens left in


def _safe_rel(rel):
    parts = rel.split("/")
    if not rel or rel.startswith("/") or "\\" in rel or any(p in ("", ".", "..") for p in parts):
        raise KitError(f"the kit names the path {rel!r}, which leaves its folder: {DAMAGED}")
    return parts


def verify(root):
    """Every file MANIFEST.sha256 lists matches its hash; KitError names the first that doesn't."""
    mpath = os.path.join(root, kf.MANIFEST)
    try:
        with open(mpath, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except FileNotFoundError:
        raise KitError(f"{kf.MANIFEST} is missing from the kit {root}: {DAMAGED}") from None
    except OSError as e:   # there but unreadable: not damage (permissions, a disk error); say what the system said
        raise KitError(f"{mpath} could not be read: {e.strerror or e}") from None
    except UnicodeDecodeError as e:
        raise KitError(f"{mpath} could not be read ({e}): {DAMAGED}") from None
    if not lines:
        raise KitError(f"{kf.MANIFEST} in {root} is empty: {DAMAGED}")
    for line in lines:
        sha, sep, rel = line.partition("  ")
        if not sep or len(sha) != 64:
            raise KitError(f"{kf.MANIFEST} in {root} has a bad line {line[:80]!r}: {DAMAGED}")
        p = os.path.join(root, *_safe_rel(rel))
        try:
            ok = sha256_file(p) == sha
        except FileNotFoundError:
            raise KitError(f"kit file {rel} is missing: {DAMAGED}") from None
        except OSError as e:   # there but unreadable: not damage; say what the system said
            raise KitError(f"kit file {rel} could not be read: {e.strerror or e} ({p})") from None
        if not ok:
            raise KitError(f"kit file {rel} does not match its manifest: {DAMAGED}")
    # romfs/ goes to elf2nro whole (--romfsdir): a file the manifest does not list is not the kit's
    listed = {line.partition("  ")[2] for line in lines}
    for dp, dn, fn in os.walk(os.path.join(root, kf.ROMFS)):
        dn.sort()
        for n in sorted(fn):
            rel = os.path.relpath(os.path.join(dp, n), root).replace(os.sep, "/")
            if rel not in listed:
                raise KitError(f"kit file {rel} is not in the manifest: {DAMAGED}")


def _unpack(zpath, work, log, force=False):
    """<work>/kit/<VERSION>/ from the zip (unpacked to a .tmp folder, then renamed), unless that folder holds this
    zip's MANIFEST.sha256 already (and not force); returns its path."""
    tmp = None
    try:
        with zipfile.ZipFile(zpath) as z:
            names = z.namelist()
            try:
                version = z.read(kf.VERSION).decode("utf-8").strip()
                manifest = z.read(kf.MANIFEST)
            except KeyError as e:
                raise KitError(f"{zpath} has no {e.args[0]}: not an engine kit, or {DAMAGED}") from None
            if not re.fullmatch(r"[A-Za-z0-9._+-]+", version) or version in (".", ".."):
                raise KitError(f"{zpath}: its VERSION {version!r} is not a version name: {DAMAGED}")
            dest = os.path.join(work, "kit", version)
            try:
                with open(os.path.join(dest, kf.MANIFEST), "rb") as f:
                    if f.read() == manifest and not force:
                        return dest
                if not force:
                    log(f"kit: {dest} holds another kit of version {version}: unpacking {zpath} again")
            except FileNotFoundError:
                pass
            for n in names:
                if not n.endswith("/"):
                    _safe_rel(n)
            tmp = dest + ".tmp"
            shutil.rmtree(tmp, ignore_errors=True)
            os.makedirs(tmp)
            z.extractall(tmp)
    except (zipfile.BadZipFile, zlib.error, EOFError) as e:
        if tmp:
            shutil.rmtree(tmp, ignore_errors=True)
        raise KitError(f"{zpath} is not a readable zip ({e}): {DAMAGED}") from None
    shutil.rmtree(dest, ignore_errors=True)
    os.replace(tmp, dest)
    log(f"kit: unpacked {zpath} to {dest}")
    return dest


def _read(root, name):
    try:
        with open(os.path.join(root, name), encoding="utf-8") as f:
            return f.read()
    except FileNotFoundError:
        raise KitError(f"kit file {name} is missing: {DAMAGED}") from None
    except OSError as e:
        raise KitError(f"kit file {name} could not be read: {e.strerror or e}") from None


def _json(root, name):
    try:
        return json.loads(_read(root, name))
    except ValueError as e:
        raise KitError(f"kit file {name} is not JSON ({e}): {DAMAGED}") from None


def open_kit(path: str, work: str, log=lambda m: None) -> Kit:
    """The kit at path (a zip, unpacked once under <work>/kit/, or a folder), its manifest checked."""
    path = os.path.abspath(path)
    if os.path.isdir(path):
        root = path
        verify(root)
    elif os.path.isfile(path):
        root = _unpack(path, os.path.abspath(work), log)
        try:
            verify(root)
        except KitError as e:   # the unpacked copy changed since: the zip is the kit
            log(f"kit: {root} no longer matches its manifest ({e}): unpacking {path} again")
            root = _unpack(path, os.path.abspath(work), log, force=True)
            verify(root)
    else:
        raise KitError(f"no kit at {path}: give --kit the kit-switch2-<VERSION>.zip (or its unpacked folder)")
    tc = _json(root, kf.TOOLCHAIN)
    nacp = _json(root, kf.NACP_JSON)
    if not isinstance(tc, dict) or "gcc" not in tc or not isinstance(tc.get("sha256"), dict):
        raise KitError(f"kit file {kf.TOOLCHAIN} lacks gcc or sha256: {DAMAGED}")
    if not isinstance(nacp, dict) or not all(k in nacp for k in ("name", "author")):
        raise KitError(f"kit file {kf.NACP_JSON} lacks name or author: {DAMAGED}")
    compile_args = _read(root, kf.COMPILE_ARGS).splitlines()
    link_args = _read(root, kf.LINK_ARGS).splitlines()
    _check_tokens(kf.COMPILE_ARGS, compile_args, COMPILE_TOKENS)
    _check_tokens(kf.LINK_ARGS, link_args, LINK_TOKENS)
    return Kit(root=root, version=_read(root, kf.VERSION).strip(), nacp_version=_read(root, kf.NACP_VERSION).strip(),
               liftversion=_read(root, kf.LIFTVERSION).strip(), compileversion=_read(root, kf.COMPILEVERSION).strip(),
               toolchain=tc, nacp=nacp, compile_args=compile_args, link_args=link_args)


def _check_tokens(name, args, allowed):
    """Every token in a template is one its command maps: a kit is refused at open, before anything is built."""
    for a in args:
        for t in _TOKEN.findall(a):
            if t not in allowed:
                why = ("which this builder's command for it does not map" if t in TOKENS
                       else "which this builder does not know (a newer kit?)")
                raise KitError(f"kit file {name} uses the token {t}, {why}: use the builder that came with this kit")


def substitute(tokens: list, mapping: dict) -> list:
    """Each argument with the kit's tokens replaced by mapping's values (in one pass: a value is never rescanned).
    KitError for a token mapping lacks or this builder does not know (a newer kit's)."""
    def one(m):
        t = m.group(0)
        if t not in mapping:
            known = "not given for this command" if t in TOKENS else "unknown to this builder (a newer kit?)"
            raise KitError(f"the kit's token {t} is {known}")
        return mapping[t]
    return [_TOKEN.sub(one, a) for a in tokens]


def compile_cmd(kit, tc, gen_dir, src, obj, debug: bool) -> list:
    """The guest compile of src into obj: compile.args for this machine; -g dropped unless debug (M4a-R11)."""
    args = substitute(kit.compile_args, {KIT: kit.root, GEN: gen_dir, DEVKITPRO: tc.devkitpro})
    if not debug:
        args = [a for a in args if not _DEBUG.fullmatch(a)]
    return [tc.gcc] + args + ["-c", src, "-o", obj]


def link_cmd(kit, tc, rsp: str, out_base: str) -> list:
    """The NRO's ELF link: link.args for this machine, the guest objects through @rsp, out_base.elf/.map."""
    return [tc.gxx] + substitute(kit.link_args, {KIT: kit.root, DEVKITPRO: tc.devkitpro, GUEST_RSP: "@" + rsp,
                                                 OUT: out_base})
