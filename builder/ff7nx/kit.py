"""Opening the engine kit (kitformat.py has its layout; format 2 only) and making its clang compile and ld.lld link
commands for this machine.

A kit zip is unpacked once, to <work>/kit/<VERSION>/ (again only when the folder there holds another kit's
MANIFEST.sha256: a kit rebuilt under the same version, or the other console's kit, which carries the same VERSION); a
kit folder is used in place. Every open checks every file MANIFEST.sha256 lists, so a damaged download or a changed file
is refused before anything is built with it.
The kit's console (Kit.console) is its CONSOLE file's key, switch1 or switch2. A kit without the file is 0.1.0's
format, a Switch 2 kit (Kit.console_note says so, for the builder's log); a CONSOLE naming any other value is refused.
"""
import json
import os
import re
import shutil
import zipfile
import zlib
from dataclasses import dataclass, field

from . import consoles
from . import kitformat as kf
from .kitformat import FORMAT2_TOKENS, GEN, GUEST_RSP, KIT, KitError, OUT  # noqa: F401  (re-exported)
from .util import sha256_file

_TOKEN = re.compile(r"@[A-Z][A-Z0-9_]*@")
# the debug-info flags dropped from the guest compile without --guest-debug: -g, -g0..3, -ggdb[N], -gdwarf[-N],
# -gsplit-dwarf, -gline-tables-only, -gz[=type], -gcolumn-info, -gno-column-info, -gbtf, -gctf[N]
_DEBUG = re.compile(r"-g(?:gdb|dwarf(?:-[2-5])?|split-dwarf|line-tables-only|z(?:=[a-z-]+)?|(?:no-)?column-info"
                    r"|btf|ctf)?[0-3]?")
DAMAGED = "the kit is damaged; download it again"
VERSION_NAME = re.compile(r"[A-Za-z0-9._+-]+")   # a kit's VERSION, the name of its folder under <work>/kit/
ICON = "sd/icon.jpg"   # the NRO's icon
OLD_KIT = "this kit is for the devkitPro builder (kit format 1); use the builder that came with it, or a newer kit"
# the tokens each template may use: what compile_cmd and link_cmd map
COMPILE_TOKENS = frozenset((KIT, GEN))
LINK_TOKENS = frozenset((KIT, GUEST_RSP, OUT))
# the folders whose files go into the NRO (the runtime block, the NACP and romfs image): each file there must be the
# manifest's, listed or not
SEALED_DIRS = (kf.LINK_DIR, "nro")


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
    final_args: list = field(default_factory=list)     # link/final.args, the tokens left in
    wrapped: frozenset = frozenset()                   # link/WRAPPED: no game object may reference one
    console: str = consoles.DEFAULT                    # CONSOLE's key (consoles.KEYS)
    console_note: "str | None" = None                  # why console is not CONSOLE's (a kit without one), for the log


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
    # link/ and nro/ go into the NRO: a file there the manifest does not list is not the kit's (an unlisted
    # nro/romfs.bin would be packed)
    listed = {line.partition("  ")[2] for line in lines}
    for d in SEALED_DIRS:
        for dp, dn, fn in os.walk(os.path.join(root, d)):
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
            if not VERSION_NAME.fullmatch(version) or version in (".", ".."):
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


NO_CONSOLE = f"no {kf.CONSOLE} file: a Switch 2 kit, 0.1.0's format"


def _console(root):
    """(the kit's console key, the note when it has no CONSOLE file); KitError for a CONSOLE that names no console."""
    if not os.path.isfile(os.path.join(root, kf.CONSOLE)):
        return consoles.DEFAULT, NO_CONSOLE
    key = _read(root, kf.CONSOLE).strip()
    if key not in consoles.KEYS:
        raise KitError(f"kit file {kf.CONSOLE} names the console {key!r}, which this builder does not know "
                       f"({', '.join(consoles.KEYS)}): use the builder that came with this kit")
    return key, None


def open_kit(path: str, work: str, log=lambda m: None, console=None) -> Kit:
    """The kit at path (a zip, unpacked once under <work>/kit/, or a folder), its manifest checked. A kit without
    FORMAT is the devkitPro builder's (format 1): refused with OLD_KIT. console: the console the build is for, named
    by the message when there is no kit at path (default consoles.DEFAULT); open_kit does not compare it with the
    kit's (the builder does, rule D2)."""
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
        raise KitError(f"no kit at {path}: give --kit the {kf.zip_name(console or consoles.DEFAULT, '<VERSION>')} "
                       "(or its unpacked folder)")
    if not os.path.isfile(os.path.join(root, kf.FORMAT)):
        raise KitError(OLD_KIT)
    fmt = _read(root, kf.FORMAT).strip()
    if fmt != kf.KIT_FORMAT:
        raise KitError(f"this kit is kit format {fmt}, which this builder does not read (it reads format "
                       f"{kf.KIT_FORMAT}): use the builder that came with the kit")
    kit_console, console_note = _console(root)
    tc = _json(root, kf.TOOLCHAIN)
    nacp = _json(root, kf.NACP_JSON)
    if not isinstance(tc, dict) or not isinstance(tc.get("llvm"), str):
        raise KitError(f"kit file {kf.TOOLCHAIN} lacks llvm: {DAMAGED}")
    if not isinstance(nacp, dict) or not all(k in nacp for k in ("name", "author")):
        raise KitError(f"kit file {kf.NACP_JSON} lacks name or author: {DAMAGED}")
    compile_args = _read(root, kf.COMPILE_ARGS).splitlines()
    final_args = _read(root, kf.FINAL_ARGS).splitlines()
    _check_tokens(kf.COMPILE_ARGS, compile_args, COMPILE_TOKENS)
    _check_tokens(kf.FINAL_ARGS, final_args, LINK_TOKENS)
    if GUEST_RSP not in final_args:
        raise KitError(f"kit file {kf.FINAL_ARGS} has no {GUEST_RSP} argument (where the game objects go): {DAMAGED}")
    wrapped = frozenset(x.strip() for x in _read(root, kf.WRAPPED).splitlines() if x.strip())
    for rel in (kf.RUNTIME_O, kf.MODULE_NAME_O, kf.LINKER_SCRIPT, kf.NRO_NACP, ICON):
        if not os.path.isfile(os.path.join(root, *rel.split("/"))):
            raise KitError(f"kit file {rel} is missing: {DAMAGED}")
    return Kit(root=root, version=_read(root, kf.VERSION).strip(), nacp_version=_read(root, kf.NACP_VERSION).strip(),
               liftversion=_read(root, kf.LIFTVERSION).strip(), compileversion=_read(root, kf.COMPILEVERSION).strip(),
               toolchain=tc, nacp=nacp, compile_args=compile_args, final_args=final_args, wrapped=wrapped,
               console=kit_console, console_note=console_note)


def console_mismatch(kit, console):
    """Rule D2's refusal when the build is for console and the kit is another console's (one line, for log.fail's
    `kit: refused: `); None when they agree. <VERSION> stays literal: the other console's kit may have another."""
    if kit.console == console:
        return None
    return (f"this kit is for the {consoles.get(kit.console).title} ({kf.zip_name(kit.console, kit.version)}), but the "
            f"build is for the {consoles.get(console).title}: use {kf.zip_name(console, '<VERSION>')}, or --console "
            f"{kit.console}")


def _check_tokens(name, args, allowed):
    """Every token in a template is one its command maps: a kit is refused at open, before anything is built."""
    for a in args:
        for t in _TOKEN.findall(a):
            if t not in allowed:
                why = ("which this builder's command for it does not map" if t in FORMAT2_TOKENS
                       else "the devkitPro builder's (kit format 1)" if t == kf.DEVKITPRO
                       else "which this builder does not know (a newer kit?)")
                raise KitError(f"kit file {name} uses the token {t}, {why}: use the builder that came with this kit")


def substitute(tokens: list, mapping: dict) -> list:
    """Each argument with the kit's tokens replaced by mapping's values (in one pass: a value is never rescanned).
    KitError for a token mapping lacks or this builder does not know (a newer kit's)."""
    def one(m):
        t = m.group(0)
        if t not in mapping:
            known = "not given for this command" if t in FORMAT2_TOKENS else "unknown to this builder (a newer kit?)"
            raise KitError(f"the kit's token {t} is {known}")
        return mapping[t]
    return [_TOKEN.sub(one, a) for a in tokens]


def compile_cmd(kit, tc, gen_dir, src, obj, debug: bool) -> list:
    """The guest compile of src into obj with clang: compile.args for this machine; -g dropped unless debug
    (M4a-R11)."""
    args = substitute(kit.compile_args, {KIT: kit.root, GEN: gen_dir})
    if not debug:
        args = [a for a in args if not _DEBUG.fullmatch(a)]
    return [tc.clang] + args + ["-c", src, "-o", obj]


def link_cmd(kit, tc, rsp: str, out_base: str) -> list:
    """The NRO's ELF link: link/final.args for this machine, the guest objects through @rsp, out_base.elf/.map.
    ld.lld is told to read the response file with POSIX quoting (link.write_rsp's) on every host: on Windows it
    would read Windows quoting otherwise. A GNU ld reads that quoting natively and does not know the option. Nothing
    is added to the kit's arguments besides (no --wrap: the block was wrapped at kit time)."""
    quoting = ["--rsp-quoting=posix"] if tc.ld_flavour == "lld" else []
    return [tc.ld] + quoting + substitute(kit.final_args, {KIT: kit.root, GUEST_RSP: "@" + rsp, OUT: out_base})
