"""After a build succeeds, the work folder's old kits and objects go (B11): each kit update would otherwise leave
its unpacked kit (<work>/kit/<VERSION>/, about 130 MB) and each new COMPILEVERSION or LLVM a full set of objects
(<work>/obj/<lift key>-<COMPILEVERSION>-clang<version>-<g|nog>/) beside the old ones.

Only folders the builder made are removed, never the ones this build used, never anything else in the work folder
(--work may be a player's own folder), and never through a link. A folder is the builder's when its name is one the
builder gives and its content is what the builder puts there:
  - kit/<VERSION>: named as kit.VERSION_NAME, holding the kit's VERSION file whose text is <VERSION>; an unfinished
    unpack, kit/<VERSION>.tmp, holds that VERSION file or the kit's MANIFEST.sha256 (else it is left as it is);
  - obj/<name>: named as compile.OBJ_DIR_NAME, holding only files named *.o, *.o.tmp or as compile.TEMPORARY (the
    compile writes nothing else there: the kit's compile.args have no -MD) and no folder.
A symlink or junction (kit/ or obj/ itself, one of their entries, or a file in one) is left as it is. A folder that
cannot be removed (a file in use on Windows) is logged and left for the next build: never an error for the build. A
failed or stopped build calls nothing here.
"""
import os
import shutil

from . import kitformat as kf
from .compile import OBJ_DIR_NAME, TEMPORARY
from .kit import VERSION_NAME

TMP = ".tmp"   # kit._unpack's unfinished unpack: <VERSION>.tmp


def _link(path):
    return os.path.islink(path) or os.path.isjunction(path)


def _size(path):
    """The bytes of the files under path (links not followed, unreadable entries skipped)."""
    total = 0
    for dp, dn, fn in os.walk(path):
        for n in fn:
            try:
                total += os.lstat(os.path.join(dp, n)).st_size
            except OSError:
                pass
    return total


def _file(path):
    return os.path.isfile(path) and not _link(path)


def _kit_folder(path, name):
    """Whether kit/<name> is a kit the builder unpacked: its VERSION says <name> (a <VERSION>.tmp: its VERSION says
    <VERSION>, or it holds MANIFEST.sha256, written before or after VERSION as the zip lists them)."""
    version = name[:-len(TMP)] if name.endswith(TMP) else name
    vpath = os.path.join(path, kf.VERSION)
    if _file(vpath):
        try:
            with open(vpath, "rb") as f:
                return f.read(256).decode("utf-8").strip() == version
        except (OSError, UnicodeDecodeError):
            return False
    return name.endswith(TMP) and _file(os.path.join(path, kf.MANIFEST))


def _obj_folder(path, name):
    """Whether obj/<name> holds only the compile's files: x.o, x.o.tmp and clang's own, no folder and no link."""
    try:
        with os.scandir(path) as it:
            return all((e.name.endswith((".o", ".o.tmp")) or TEMPORARY.fullmatch(e.name))
                       and e.is_file(follow_symlinks=False) and not _link(e.path) for e in it)
    except OSError:   # unreadable: not known to be the builder's
        return False


def _old(area, keep, named, ours):
    """The folders in area (kit/ or obj/) whose names `named` matches and that ours(path, name) says the builder made,
    but keep (this build's) and links."""
    if not os.path.isdir(area) or _link(area):
        return []
    keep = os.path.normcase(os.path.abspath(keep)) if keep else None
    old = []
    with os.scandir(area) as it:
        for e in it:
            if e.name in (".", "..") or not named.fullmatch(e.name) or _link(e.path) or not e.is_dir():
                continue
            if os.path.normcase(os.path.abspath(e.path)) != keep and ours(e.path, e.name):
                old.append(e.path)
    return sorted(old)


def prune_work(work, kit_root, obj_dir, log=lambda m: None):
    """Remove <work>/kit/* but kit_root (this build's kit) and <work>/obj/* but obj_dir (this build's objects), each
    logged with its size; returns the bytes freed."""
    work = os.path.abspath(work)
    freed = 0
    for what, area, keep, named, ours in (
            ("an older kit, unpacked", os.path.join(work, "kit"), kit_root, VERSION_NAME, _kit_folder),
            ("objects of another kit or LLVM", os.path.join(work, "obj"), obj_dir, OBJ_DIR_NAME, _obj_folder)):
        try:
            old = _old(area, keep, named, ours)
        except OSError as e:
            log(f"{area} could not be read ({e.strerror or e}): nothing removed there")
            continue
        for path in old:
            size = _size(path)
            try:
                shutil.rmtree(path)
            except OSError as e:
                log(f"{path} ({what}) could not be removed ({e.strerror or e}): left for the next build")
                continue
            freed += size
            log(f"removed {path} ({what}, {size / (1 << 20):.0f} MB)")
    return freed
