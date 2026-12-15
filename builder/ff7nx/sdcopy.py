"""--sd DIR: a staged out/ copied to a folder laid out as the SD card's root (the card in the PC's reader, or any
folder), with ftp.push's rules: ftp.push_out and ftp.sync run over FolderConn, a folder that answers as the console's
FTP server does. So out/sd is copied over the folder (a file is skipped when it is the same size there and its
sha256 is the one <out>/.pushed.json recorded for this folder), and out/sd-seed only where the folder has no such
file (reseed: always).
"""
import contextlib
import io
import os
import shutil
import sys

from . import ftp


class SdCopyError(Exception):
    pass


def _key(path):
    return os.path.normcase(os.path.realpath(os.path.abspath(path)))


def inside(path, folder) -> bool:
    """Whether path is folder or under it (links resolved; the case ignored where the filesystem does)."""
    p, f = _key(path), _key(folder)
    return p == f or p.startswith(f.rstrip(os.sep) + os.sep)


class FolderConn:
    """The part of ftp.Conn that ftp.sync uses, on a local folder: "/a/b" is <root>/a/b. Every file is written to
    <name>.part and renamed, so an interrupted copy never leaves a partial file under the real name (a partial seed
    file would be kept as the player's)."""

    has_mlsd = has_size = has_mdtm = has_mfmt = True

    def __init__(self, root):
        self.root = root

    def _local(self, rpath):
        parts = [p for p in rpath.split("/") if p]
        return os.path.join(self.root, *parts)

    def note(self, msg):
        print(msg)

    def list_dir(self, rdir):
        d = self._local(rdir)
        if not os.path.isdir(d):
            return None
        out = {}
        with os.scandir(d) as it:
            for e in it:
                if e.is_file():
                    st = e.stat()
                    out[e.name] = ("file", st.st_size, int(st.st_mtime))
                elif e.is_dir():
                    out[e.name] = ("dir", None, None)
        return out

    def stat(self, rpath):
        p = self._local(rpath)
        if not os.path.isfile(p):
            return None
        st = os.stat(p)
        return (st.st_size, int(st.st_mtime))

    def exists(self, rpath, listing=None):
        if listing is not None:
            e = listing.get(rpath.rsplit("/", 1)[-1])
            return bool(e and e[0] == "file")
        return self.stat(rpath) is not None

    def put(self, local, remote, mtime=None):
        dst = self._local(remote)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        tmp = dst + ".part"
        try:
            shutil.copyfile(local, tmp)
            if mtime is not None:
                try:
                    os.utime(tmp, (mtime, mtime))
                except OSError:
                    pass   # a card's filesystem may not keep it; the hashes decide what is copied, not the dates
            os.replace(tmp, dst)
        except BaseException:
            if os.path.lexists(tmp):
                os.remove(tmp)
            raise


class _Lines(io.TextIOBase):
    """A stdout whose every line goes to log; log itself prints to the stdout this replaced."""

    def __init__(self, log):
        self.log, self.buf, self.stdout = log, "", sys.stdout

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            self.finish(line)
        return len(s)

    def finish(self, line):
        with contextlib.redirect_stdout(self.stdout):
            self.log(line)


def install_to(out: str, dest: str, reseed: bool, log) -> ftp.SyncReport:
    """Copy out/sd and out/sd-seed to dest (ftp.push_out's rules over FolderConn). Each line ftp.sync prints goes to
    log. SdCopyError for a dest inside out, a dest that is not a folder, or an out with nothing staged."""
    out, dest = os.path.abspath(out), os.path.abspath(dest)
    if inside(dest, out):
        raise SdCopyError(f"{dest} is inside the build's own folder {out}: choose the SD card's folder (its root)")
    if not os.path.isdir(dest):
        raise SdCopyError(f"{dest} is not there (is the SD card in?): put the card in, or choose an existing folder")
    try:
        ftp.check_staged(out)
    except ftp.FtpToolError as e:
        raise SdCopyError(str(e)) from None
    w = _Lines(log)
    with contextlib.redirect_stdout(w):
        pushed = ftp.Pushed(out, "folder:" + _key(dest), log=print)
        rep = ftp.push_out(FolderConn(dest), out, pushed, reseed=reseed)
    if w.buf:
        w.finish(w.buf)
    return rep
