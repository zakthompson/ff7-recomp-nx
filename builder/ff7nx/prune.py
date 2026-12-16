"""After a build succeeds, the work folder's old kits and objects go (B11): each kit update would otherwise leave
its unpacked kit (<work>/kit/<VERSION>/, about 130 MB) and each new COMPILEVERSION or LLVM a full set of objects
(<work>/obj/<lift key>-<COMPILEVERSION>-clang<version>-<g|nog>/) beside the old ones.

Only folders named as the builder names them are removed (kit.VERSION_NAME, compile.OBJ_DIR_NAME; an unfinished
<VERSION>.tmp unpack matches too), never the ones this build used, never anything else in the work folder, and never
through a link: a symlink or junction (kit/ or obj/ itself, or one of their entries) is left as it is. A folder that
cannot be removed (a file in use on Windows) is logged and left for the next build: never an error for the build. A
failed or stopped build calls nothing here.
"""
import os
import shutil

from .compile import OBJ_DIR_NAME
from .kit import VERSION_NAME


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


def _old(area, keep, named):
    """The folders in area (kit/ or obj/) whose names `named` matches, but keep (this build's) and links."""
    if not os.path.isdir(area) or _link(area):
        return []
    keep = os.path.normcase(os.path.abspath(keep)) if keep else None
    old = []
    with os.scandir(area) as it:
        for e in it:
            if e.name in (".", "..") or not named.fullmatch(e.name) or _link(e.path) or not e.is_dir():
                continue
            if os.path.normcase(os.path.abspath(e.path)) != keep:
                old.append(e.path)
    return sorted(old)


def prune_work(work, kit_root, obj_dir, log=lambda m: None):
    """Remove <work>/kit/* but kit_root (this build's kit) and <work>/obj/* but obj_dir (this build's objects), each
    logged with its size; returns the bytes freed."""
    work = os.path.abspath(work)
    freed = 0
    for what, area, keep, named in (("an older kit, unpacked", os.path.join(work, "kit"), kit_root, VERSION_NAME),
                                    ("objects of another kit or LLVM", os.path.join(work, "obj"), obj_dir,
                                     OBJ_DIR_NAME)):
        try:
            old = _old(area, keep, named)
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
