"""FTP to the console (the ftpd homebrew on the Switch 1 or Switch 2), shared by the builder and the dev tool
tools/nx/ftp.py.

connect(), Conn.put/get/mv, sync() (new or changed files; with seed_only, files already on the card are kept) and
push() (out/sd/, then out/sd-seed/ seed-only: push_out, whose rules sdcopy.install_to shares). The command line is
tools/nx/ftp.py.
"""
import calendar
import ftplib
import hashlib
import json
import os
import posixpath
import sys
import time
from dataclasses import dataclass

DEFAULT_PORT = 1337


class FtpToolError(Exception):
    pass


def _mtime_from_fact(s):
    """'YYYYMMDDHHMMSS[.sss]' (UTC, RFC 3659) -> epoch seconds."""
    s = s.strip()[:14]
    return calendar.timegm(time.strptime(s, "%Y%m%d%H%M%S"))


def _fact_from_mtime(t):
    return time.strftime("%Y%m%d%H%M%S", time.gmtime(int(t)))


def _abs(remote):
    return posixpath.normpath("/" + remote.lstrip("/")) if remote not in ("", "/") else "/"


class Conn:
    def __init__(self, host, port, user="anonymous", password="", timeout=30.0):
        self.ftp = ftplib.FTP()
        feat = set()
        try:
            self.ftp.connect(host, port, timeout=timeout)
            self.ftp.login(user, password)
            self.ftp.set_pasv(True)
            self.ftp.voidcmd("TYPE I")
            try:
                for line in self.ftp.sendcmd("FEAT").splitlines()[1:-1]:
                    if line.strip():
                        feat.add(line.split()[0].upper())
            except ftplib.error_perm:
                pass  # no FEAT: no extensions
        except BaseException:
            self.ftp.close()
            raise
        self.has_mlsd = "MLST" in feat  # RFC 3659: MLST implies MLSD
        self.has_mdtm = "MDTM" in feat
        self.has_size = "SIZE" in feat
        self.has_mfmt = "MFMT" in feat
        self._said = set()
        self._dirs = {"/"}

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        try:
            self.ftp.quit()
        except ftplib.all_errors:
            self.ftp.close()

    def note(self, msg):
        """Say something about the server once per connection (stderr)."""
        if msg not in self._said:
            self._said.add(msg)
            print(f"ftp: {msg}", file=sys.stderr)

    # remote metadata ------------------------------------------------------------------------
    def list_dir(self, rdir):
        """{name: (type, size, mtime or None)} via MLSD, or None if the folder is missing.
        Only with MLSD; without it, callers use stat()."""
        try:
            out = {}
            for name, facts in self.ftp.mlsd(rdir):
                t = facts.get("type", "").lower()
                if t in ("cdir", "pdir") or name in (".", ".."):
                    continue
                size = int(facts["size"]) if "size" in facts else None
                mtime = _mtime_from_fact(facts["modify"]) if "modify" in facts else None
                out[name] = (t, size, mtime)
            return out
        except ftplib.error_perm:
            # servers differ on a missing folder (550, 501): it is missing if we can't enter it
            try:
                self.ftp.cwd(rdir)
            except ftplib.error_perm:
                return None
            raise

    def stat(self, rpath):
        """(size, mtime or None) of a remote file via SIZE/MDTM, or None if missing."""
        if not self.has_size:
            return None
        try:
            size = self.ftp.size(rpath)
        except ftplib.error_perm as e:
            if str(e).startswith("550"):
                return None
            raise
        mtime = None
        if self.has_mdtm:
            mtime = _mtime_from_fact(self.ftp.voidcmd(f"MDTM {rpath}").split()[1])
        return (size, mtime)

    # transfers ------------------------------------------------------------------------------
    def ensure_dir(self, rdir):
        rdir = _abs(rdir)
        if rdir in self._dirs:
            return
        parent = posixpath.dirname(rdir)
        if parent != rdir:
            self.ensure_dir(parent)
        try:
            self.ftp.cwd(rdir)
        except ftplib.error_perm:
            self.ftp.mkd(rdir)
        self._dirs.add(rdir)

    def put(self, local, remote, mtime=None):
        remote = _abs(remote)
        self.ensure_dir(posixpath.dirname(remote))
        with open(local, "rb") as f:
            self.ftp.storbinary(f"STOR {remote}", f)
        if mtime is not None and self.has_mfmt:
            try:
                self.ftp.voidcmd(f"MFMT {_fact_from_mtime(mtime)} {remote}")
            except ftplib.error_perm as e:
                self.has_mfmt = False
                self.note(f"MFMT failed ({e}): comparing mtimes as for a server without MFMT")

    def get(self, remote, local):
        remote = _abs(remote)
        parent = os.path.dirname(os.path.abspath(local))
        os.makedirs(parent, exist_ok=True)
        tmp = local + ".part"
        try:
            with open(tmp, "wb") as f:
                self.ftp.retrbinary(f"RETR {remote}", f.write)
            os.replace(tmp, local)
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise

    def mv(self, src, dst):
        """Rename a remote file (RNFR/RNTO), making the destination's folders."""
        src, dst = _abs(src), _abs(dst)
        self.ensure_dir(posixpath.dirname(dst))
        self.ftp.rename(src, dst)

    def exists(self, rpath, listing=None):
        """Whether a remote file is on the card: from the folder's MLSD listing when given, else SIZE."""
        if listing is not None:
            e = listing.get(posixpath.basename(rpath))
            return bool(e and e[0] == "file")
        return self.stat(rpath) is not None


def parse_target(s):
    """"HOST:PORT" (the console's FTP server, as its app shows it) -> (host, port); ValueError when it is not one."""
    host, sep, port = s.rpartition(":")
    host, port = host.strip(), port.strip()   # "192.0.2.5 : 5000" as typed: the spaces are not the address
    if (not sep or not host or any(c.isspace() for c in host) or not port.isdigit()
            or not 0 < int(port) < 65536):
        raise ValueError(f"{s!r} is not HOST:PORT")
    return host, int(port)


def connect(host, port=DEFAULT_PORT, user="anonymous", password="", timeout=30.0):
    return Conn(host, port, user, password, timeout)


def _unchanged(conn, remote, size, mtime):
    """remote: (size, mtime or None) or None."""
    if remote is None or remote[0] != size:
        return False
    if remote[1] is None:
        if conn.has_mlsd or conn.has_mdtm:
            # the server reports mtimes, but not for this file: said once, not per file
            conn.note("the server gave no mtime for some files (MLST without modify): those are compared by size only")
        return True  # size only (sync said so once already when the server reports no mtimes)
    if conn.has_mfmt:
        return remote[1] == int(mtime)
    return remote[1] >= int(mtime)


PUSHED_NAME = ".pushed.json"


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


class Pushed:
    """<out>/.pushed.json: {"<host>:<port>": {"<remote path>": "<sha256>"}}, what was last pushed to each console
    (and to each folder sdcopy.install_to copied to: "folder:<path>").
    A file is skipped only when the card holds a file of the same size and its sha256 is the one recorded here.
    An entry is written (atomically) after that file's upload succeeded; a corrupt file counts as empty."""

    def __init__(self, out, key, log=print):
        """key: what was pushed to: "<host>:<port>" for a console (push), "folder:<path>" for a folder (sdcopy)."""
        self.path = os.path.join(out, PUSHED_NAME)
        self.key = key
        self._all = {}
        self._hashes = {}   # (path, size, mtime_ns) -> sha256, for this run
        try:
            with open(self.path, encoding="utf-8") as f:
                data = json.load(f)
            if not isinstance(data, dict):
                raise ValueError("not an object")
            self._all = data
        except FileNotFoundError:
            pass
        except (OSError, ValueError) as e:
            log(f"push: {PUSHED_NAME} is unreadable ({e}): treated as empty, every file is uploaded")
        if not isinstance(self._all.get(self.key), dict):
            self._all[self.key] = {}
        self.entries = self._all[self.key]

    def sha(self, path):
        st = os.stat(path)
        k = (path, st.st_size, st.st_mtime_ns)
        if k not in self._hashes:
            self._hashes[k] = sha256_file(path)
        return self._hashes[k]

    def matches(self, rpath, lpath):
        return self.entries.get(rpath) == self.sha(lpath)

    def record(self, rpath, lpath):
        self.entries[rpath] = self.sha(lpath)
        tmp = self.path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self._all, f, indent=1, sort_keys=True)
        os.replace(tmp, self.path)


@dataclass
class SyncReport:
    uploaded: int = 0
    skipped: int = 0   # unchanged on the card
    kept: int = 0      # seed-only files that were already on the card

    def __add__(self, other):
        return SyncReport(self.uploaded + other.uploaded, self.skipped + other.skipped, self.kept + other.kept)


def sync(conn, localdir, remotedir, seed_only=False, force=False, pushed=None):
    """Upload the files under localdir that are new or changed. With seed_only, a file already on the card is kept
    (said per file); with force, every file is uploaded. With pushed (a Pushed), a file is skipped only when its size on
    the card is equal and its sha256 is what was last pushed; otherwise (no pushed) size and mtime decide.
    Returns a SyncReport."""
    if not os.path.isdir(localdir):
        raise FtpToolError(f"{localdir}: not a folder")
    remotedir = _abs(remotedir)
    if seed_only and not (conn.has_mlsd or conn.has_size):
        raise FtpToolError("the server has neither MLSD nor SIZE, so seed-only files can't be told from absent ones: "
                           "refusing to overwrite the card's copies (use --reseed to overwrite them)")
    if not (conn.has_mlsd or conn.has_mdtm):
        conn.note("the server reports no mtimes (no MLST/MDTM): sync compares sizes only, so a changed file of the same size is not re-uploaded")
    elif not conn.has_mfmt:
        conn.note("the server can't set mtimes (no MFMT): a file counts as unchanged when its size matches and the remote copy is no older than the local one")
    if not conn.has_mlsd and not conn.has_size:
        conn.note("the server has neither MLSD nor SIZE: every file is uploaded")
    rep = SyncReport()
    for dirpath, dirnames, filenames in os.walk(localdir):
        dirnames.sort()
        rel = os.path.relpath(dirpath, localdir)
        rdir = remotedir if rel == "." else posixpath.join(remotedir, *rel.split(os.sep))
        listing = conn.list_dir(rdir) if conn.has_mlsd else None
        for name in sorted(filenames):
            lpath = os.path.join(dirpath, name)
            st = os.stat(lpath)
            rpath = posixpath.join(rdir, name)
            if seed_only and not force:
                if conn.has_mlsd:
                    on_card = conn.exists(rpath, listing or {})
                else:
                    on_card = conn.exists(rpath)
                if on_card:
                    rep.kept += 1
                    print(f"kept {rpath} (seed-only: already on the card)")
                    continue
            if conn.has_mlsd:
                entry = (listing or {}).get(name)
                remote = (entry[1], entry[2]) if entry and entry[0] == "file" else None
            else:
                remote = conn.stat(rpath)
            if pushed is not None:
                same = remote is not None and remote[0] == st.st_size and pushed.matches(rpath, lpath)
            else:
                same = _unchanged(conn, remote, st.st_size, st.st_mtime)
            if not force and same:
                rep.skipped += 1
                continue
            conn.put(lpath, rpath, mtime=st.st_mtime)
            if pushed is not None:
                pushed.record(rpath, lpath)
            rep.uploaded += 1
            print(f"put {rpath} ({st.st_size} bytes)")
    print(f"sync {localdir} -> {remotedir}: {rep.uploaded} uploaded, {rep.skipped} unchanged"
          + (f", {rep.kept} kept" if seed_only else ""))
    return rep


def mv(conn, src, dst):
    conn.mv(src, dst)
    print(f"mv {_abs(src)} -> {_abs(dst)}")


def push_out(conn, out, pushed, reseed=False):
    """The push's rules, for any conn (a console's Conn, or sdcopy's folder): out/sd/ to the SD card's root, then
    out/sd-seed/ seed-only (written only where absent on the card; reseed overwrites them); a file is skipped when
    pushed (a Pushed) says the card has it. Returns the two SyncReports summed."""
    sd, seed = os.path.join(out, "sd"), os.path.join(out, "sd-seed")
    rep = sync(conn, sd, "/", pushed=pushed)
    if os.path.isdir(seed):
        if reseed:
            print("push: --reseed: the card's seed files are overwritten")
        rep = rep + sync(conn, seed, "/", seed_only=not reseed, force=reseed, pushed=pushed)
    else:
        print(f"push: no {seed} folder: no seed files pushed")
    return rep


def check_staged(out):
    """FtpToolError unless out/sd is a folder."""
    sd = os.path.join(out, "sd")
    if not os.path.isdir(sd):
        raise FtpToolError(f"nothing staged: {sd} is not a folder (run stage first)")


def push(out, host, port=DEFAULT_PORT, reseed=False):
    """out/sd/ and out/sd-seed/ to the console's SD card root over FTP (push_out). Returns the SyncReport."""
    check_staged(out)
    pushed = Pushed(out, f"{host}:{port}", log=print)
    with connect(host, port) as conn:
        return push_out(conn, out, pushed, reseed=reseed)
