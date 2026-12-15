#!/usr/bin/env python3
"""FTP to the Switch 2 (the ftpd homebrew on the console): ship builds, read logs back.

usage: ftp.py [--host H] [--port P] [--user U] [--password W] COMMAND ...
  put  <local> <remote>       upload one file (makes the remote folders)
  get  <remote> <local>       download one file (makes the local folders)
  ls   <remote>               list a remote folder
  mv   <from> <to>            rename a remote file (RNFR/RNTO)
  sync <localdir> <remotedir> upload the files under localdir that are new or changed

sync skips a file when its size and mtime match the remote copy. How mtimes are compared depends on
what the server can do, and is said once per run on stderr:
  - MFMT: after each upload the remote mtime is set to the local one; they must be equal.
  - MLST/MLSD or MDTM but no MFMT (the console's ftpd): the remote mtime is the upload time, so a
    file is unchanged when the remote copy is no older than the local one.
  - neither: size only.
Passive mode, binary transfers; the default login is anonymous. Any failure exits nonzero.
The console: --host/--port, else FF7NX_CONSOLE (HOST:PORT; the environment, or tools/env.local.sh: see
tools/nx/nx_console.py). There is no default host.
The code is builder/ff7nx/ftp.py (shared with the builder); this is its command line.
"""
import argparse
import ftplib
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "builder"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nx_console  # noqa: E402
from ff7nx.ftp import (DEFAULT_PORT, Conn, FtpToolError, SyncReport, _abs, connect, mv, push,  # noqa: E402,F401
                       sync)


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
    ap.add_argument("--host", help="the console (default: FF7NX_CONSOLE's host)")
    ap.add_argument("--port", type=int, help=f"its FTP port (default: FF7NX_CONSOLE's, else {DEFAULT_PORT})")
    ap.add_argument("--user", default="anonymous")
    ap.add_argument("--password", default="")
    ap.add_argument("--timeout", type=float, default=30.0)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("put"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("get"); p.add_argument("remote"); p.add_argument("local")
    p = sub.add_parser("ls"); p.add_argument("remote")
    p = sub.add_parser("mv"); p.add_argument("src"); p.add_argument("dst")
    p = sub.add_parser("sync"); p.add_argument("localdir"); p.add_argument("remotedir")
    a = nx_console.resolve(ap, ap.parse_args(argv), DEFAULT_PORT)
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
            elif a.cmd == "mv":
                mv(conn, a.src, a.dst)
            else:
                sync(conn, a.localdir, a.remotedir)
    except (FtpToolError,) + ftplib.all_errors as e:
        print(f"ftp.py {a.cmd}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
