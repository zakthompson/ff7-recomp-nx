"""--sd DIR: a staged out/ copied to a folder laid out as the SD card's root (the card in the PC's reader, or any
folder), with ftp.push's rules: ftp.push_out and ftp.sync run over FolderConn, a folder that answers as the console's
FTP server does. So out/sd is copied over the folder (a file is skipped when it is the same size there and its
sha256 is the one <out>/.pushed.json recorded for this card: ftp.open_pushed), and out/sd-seed only where the folder
has no such file (reseed: always).
"""
import contextlib
import errno
import io
import os
import sys

from . import ftp

# a flush that the drive or its filesystem doesn't know. EBADF is what Windows' C library makes of every failed one, so
# there a bad write isn't told apart; a card that is gone still ends the copy, at the rename
CANT_FLUSH = {errno.EINVAL, errno.ENOTSUP, errno.EOPNOTSUPP, errno.ENOSYS, errno.EBADF}


class SdCopyError(Exception):
    pass


class FolderGone(SdCopyError):
    """There is no such folder: the card isn't in."""


def _key(path):
    return os.path.normcase(os.path.realpath(os.path.abspath(path)))


def inside(path, folder) -> bool:
    """Whether path is folder or under it (links resolved; the case ignored where the filesystem does)."""
    p, f = _key(path), _key(folder)
    return p == f or p.startswith(f.rstrip(os.sep) + os.sep)


class FolderConn:
    """The part of ftp.Conn that ftp.sync uses, on a local folder: "/a/b" is <root>/a/b. Every file is written to
    <name>.part, flushed to the card and renamed, so neither an interrupted copy nor a card that is pulled without
    ejecting leaves a partial file under the real name (a seed file would be kept as the player's, any other skipped
    by every later copy)."""

    has_mlsd = has_size = has_mdtm = has_mfmt = True

    file_cost = 2 << 20   # as ftp.Conn's: what goes to a card in the time that a file's folder entries and flush take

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

    def exists(self, rpath):
        return self.stat(rpath) is not None

    def put(self, local, remote, mtime=None, on_bytes=None, replace=True):
        """Copy a file, by way of <name>.part. on_bytes and replace as in ftp.Conn.put."""
        try:
            with open(local, "rb") as f:
                self._store(f, remote, mtime, on_bytes, replace)
        except OSError as e:
            if e.filename is None:   # a read or a write that fails (a full card) names no file
                e.filename = local
            raise

    def read_text(self, remote):
        """The text of a small file, or None if there is none; ftp.Unreadable if it is there, but can't be read."""
        try:
            with open(self._local(remote), "rb") as f:
                return f.read().decode("utf-8", errors="replace")
        except FileNotFoundError:
            return None
        except OSError as e:
            raise ftp.Unreadable(str(e)) from e

    def write_text(self, remote, text, replace=True):
        """Write a small file, as put does."""
        self._store(io.BytesIO(text.encode("utf-8")), remote, replace=replace)

    def _store(self, f, remote, mtime=None, on_bytes=None, replace=True):
        dst = self._local(remote)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        tmp = dst + ".part"
        try:
            with open(tmp, "wb") as t:
                while block := f.read(1 << 20):
                    t.write(block)
                    if on_bytes:
                        on_bytes(len(block))
                t.flush()
                try:
                    os.fsync(t.fileno())
                except OSError as e:
                    if e.errno not in CANT_FLUSH:
                        raise
            if mtime is not None:
                try:
                    os.utime(tmp, (mtime, mtime))
                except OSError:
                    pass   # a card's filesystem may not keep it; the hashes decide what is copied, not the dates
            if not replace and os.path.lexists(dst):
                raise FileExistsError(errno.EEXIST, os.strerror(errno.EEXIST), dst)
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


def install_to(out: str, dest: str, reseed: bool, log, on_progress=None) -> ftp.SyncReport:
    """Copy out/sd and out/sd-seed to dest (ftp.push_out's rules over FolderConn). Each line ftp.sync prints goes to
    log; on_progress as in ftp.push_out. SdCopyError for a dest inside out, a dest that is not a folder (FolderGone), or
    an out with nothing staged."""
    out, dest = os.path.abspath(out), os.path.abspath(dest)
    if inside(dest, out):
        raise SdCopyError(f"{dest} is inside the build's own folder {out}: choose the SD card's folder (its root)")
    if not os.path.isdir(dest):
        raise FolderGone(f"{dest} is not there (is the SD card in?): put the card in, or choose an existing folder")
    try:
        ftp.check_staged(out)
    except ftp.FtpToolError as e:
        raise SdCopyError(str(e)) from None
    w = _Lines(log)

    def progress(done, total, **found):
        with contextlib.redirect_stdout(w.stdout):   # as for log: what it prints is no line of the copy
            on_progress(done, total, **found)

    with contextlib.redirect_stdout(w):
        conn = FolderConn(dest)
        pushed = ftp.open_pushed(conn, out, "folder:" + _key(dest), log=print)
        rep = ftp.push_out(conn, out, pushed, reseed=reseed, on_progress=progress if on_progress else None)
    if w.buf:
        w.finish(w.buf)
    return rep
