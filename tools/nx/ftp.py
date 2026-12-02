#!/usr/bin/env python3
"""FTP to the Switch 2 (the ftpd homebrew on the console): ship builds, read logs back.

usage: ftp.py [--host H] [--port P] [--user U] [--password W] COMMAND ...
  put  <local> <remote>       upload one file (makes the remote folders)
  get  <remote> <local>       download one file (makes the local folders)
  ls   <remote>               list a remote folder
  sync <localdir> <remotedir> upload the files under localdir that are new or changed

sync skips a file when its size and mtime match the remote copy. How mtimes are compared depends on
what the server can do, and is said once per run on stderr:
  - MFMT: after each upload the remote mtime is set to the local one; they must be equal.
  - MLST/MLSD or MDTM but no MFMT (the console's ftpd): the remote mtime is the upload time, so a
    file is unchanged when the remote copy is no older than the local one.
  - neither: size only.
Passive mode, binary transfers; the default login is anonymous. Any failure exits nonzero.
The builder (M4) reuses connect(), put() and sync().
"""
import argparse
import calendar
import ftplib
import os
import posixpath
import sys
import time

DEFAULT_HOST = "192.168.1.27"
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
            print(f"ftp.py: {msg}", file=sys.stderr)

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


def connect(host=DEFAULT_HOST, port=DEFAULT_PORT, user="anonymous", password="", timeout=30.0):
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


def sync(conn, localdir, remotedir):
    """Upload the files under localdir that are new or changed. Returns how many were uploaded."""
    if not os.path.isdir(localdir):
        raise FtpToolError(f"{localdir}: not a folder")
    remotedir = _abs(remotedir)
    if not (conn.has_mlsd or conn.has_mdtm):
        conn.note("the server reports no mtimes (no MLST/MDTM): sync compares sizes only, so a changed file of the same size is not re-uploaded")
    elif not conn.has_mfmt:
        conn.note("the server can't set mtimes (no MFMT): a file counts as unchanged when its size matches and the remote copy is no older than the local one")
    if not conn.has_mlsd and not conn.has_size:
        conn.note("the server has neither MLSD nor SIZE: every file is uploaded")
    uploaded = unchanged = 0
    for dirpath, dirnames, filenames in os.walk(localdir):
        dirnames.sort()
        rel = os.path.relpath(dirpath, localdir)
        rdir = remotedir if rel == "." else posixpath.join(remotedir, *rel.split(os.sep))
        listing = conn.list_dir(rdir) if conn.has_mlsd else None
        for name in sorted(filenames):
            lpath = os.path.join(dirpath, name)
            st = os.stat(lpath)
            rpath = posixpath.join(rdir, name)
            if conn.has_mlsd:
                entry = (listing or {}).get(name)
                remote = (entry[1], entry[2]) if entry and entry[0] == "file" else None
            else:
                remote = conn.stat(rpath)
            if _unchanged(conn, remote, st.st_size, st.st_mtime):
                unchanged += 1
                continue
            conn.put(lpath, rpath, mtime=st.st_mtime)
            uploaded += 1
            print(f"put {rpath} ({st.st_size} bytes)")
    print(f"sync {localdir} -> {remotedir}: {uploaded} uploaded, {unchanged} unchanged")
    return uploaded


def ls(conn, remote):
    remote = _abs(remote)
    if conn.has_mlsd:
        listing = conn.list_dir(remote)
        if listing is None:
            raise FtpToolError(f"{remote}: no such folder")
        for name in sorted(listing):
            t, size, mtime = listing[name]
            when = time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(mtime)) if mtime is not None else "-"
            print(f"{t:4} {size if size is not None else '-':>12} {when} UTC  {name}")
    else:
        conn.ftp.retrlines(f"LIST {remote}", print)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--user", default="anonymous")
    ap.add_argument("--password", default="")
    ap.add_argument("--timeout", type=float, default=30.0)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("put"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("get"); p.add_argument("remote"); p.add_argument("local")
    p = sub.add_parser("ls"); p.add_argument("remote")
    p = sub.add_parser("sync"); p.add_argument("localdir"); p.add_argument("remotedir")
    a = ap.parse_args(argv)
    try:
        with connect(a.host, a.port, a.user, a.password, a.timeout) as conn:
            if a.cmd == "put":
                if not os.path.isfile(a.local):
                    raise FtpToolError(f"{a.local}: not a file")
                conn.put(a.local, a.remote)
                print(f"put {_abs(a.remote)} ({os.path.getsize(a.local)} bytes)")
            elif a.cmd == "get":
                conn.get(a.remote, a.local)
                print(f"got {_abs(a.remote)} -> {a.local} ({os.path.getsize(a.local)} bytes)")
            elif a.cmd == "ls":
                ls(conn, a.remote)
            else:
                sync(conn, a.localdir, a.remotedir)
    except (FtpToolError,) + ftplib.all_errors as e:
        print(f"ftp.py {a.cmd}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
