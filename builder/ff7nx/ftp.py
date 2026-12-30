"""FTP to the console (the ftpd homebrew on the Switch 1 or Switch 2), shared by the builder and the dev tool
tools/nx/ftp.py.

connect(), Conn.put/get/mv, sync() (new or changed files; with seed_only, files already on the card are kept) and
push() (out/sd/, then out/sd-seed/ seed-only: push_out, whose rules sdcopy.install_to shares). The command line is
tools/nx/ftp.py.

A push may break off at any point (Wi-Fi, a console that sleeps, a cancel), and the next one repairs it: a file gets its
name on the card only once it is whole (Conn.put), and what the card is known to hold never says more than it holds
(Pushed, open_pushed).
"""
import calendar
import contextlib
import ftplib
import hashlib
import io
import json
import os
import posixpath
import re
import socket
import struct
import sys
import time
import uuid
from dataclasses import dataclass

from .util import Progress

DEFAULT_PORT = 1337


class FtpToolError(Exception):
    pass


class ConnectFailed(FtpToolError):
    """push() could not connect or log in, so nothing was sent; its text is the reason, its __cause__ the error."""


class Unreadable(FtpToolError):
    """A file that is there, but can't be read."""


# a command refused on a connection that goes on; ftplib has 4xx and 5xx apart, but servers differ on which they use
REFUSED = (ftplib.error_temp, ftplib.error_perm)


def _none_there(e):
    """Whether a refusal says that the file or folder isn't there (or can't be used just now: it looks the same). For
    a missing file the console's ftpd answers 450 to RETR and 550 to the rest; not 421 or 425, which are about the
    connection."""
    return str(e)[:3] in ("450", "550")


def _mtime_from_fact(s):
    """'YYYYMMDDHHMMSS[.sss]' (UTC, RFC 3659) -> epoch seconds."""
    s = s.strip()[:14]
    return calendar.timegm(time.strptime(s, "%Y%m%d%H%M%S"))


def _fact_from_mtime(t):
    return time.strftime("%Y%m%d%H%M%S", time.gmtime(int(t)))


def _abs(remote):
    return posixpath.normpath("/" + remote.lstrip("/")) if remote not in ("", "/") else "/"


class ConsoleFTP(ftplib.FTP):
    """ftplib's FTP, which closes the data connections that the server sends on with a reset. The server closes those
    first, so its side of each stays in TIME_WAIT for a while, and the console has very little memory for sockets:
    after 7 quick MLSD or RETR the Switch 1's sys-ftpd accepts the next data connection, but its "150" never comes, and
    the push timed out (the server answers again after 6 to 10 s). With the reset the server never gets to TIME_WAIT (it
    is in FIN_WAIT_2 then, which the reset ends): 120 MLSD in a row without a stall (measured 2026-12-29). By then all
    the data is read; a close before the end is an abort anyway. Never for STOR: a reset could throw away what the card
    hasn't got yet, and there the PC closes first (120 in a row without a stall too)."""
    resets = True       # False: this server takes a reset for a broken transfer (Conn._read)
    was_reset = False   # whether a data connection got the option since the caller last cleared this

    def ntransfercmd(self, cmd, rest=None):
        conn, size = super().ntransfercmd(cmd, rest)
        if self.resets and cmd.split(" ")[0].upper() in ("MLSD", "NLST", "LIST", "RETR"):
            # struct linger (on, 0 seconds): two unsigned shorts on Windows, two ints elsewhere
            linger = struct.pack("HH" if sys.platform == "win32" else "ii", 1, 0)
            with contextlib.suppress(OSError):   # the connection is gone already: the read says so
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, linger)
                self.was_reset = True
        return conn, size


class Conn:
    # What a file counts in on_progress on top of its bytes. A small one costs its commands (on a card, its folder
    # entries: sdcopy.FolderConn), not its bytes: most of a card's 2,000 files are pictures of some 100 kB, and in bytes
    # alone they hardly moved the count while they took most of the time. It is about what goes over in that time:
    # some 300 KiB on a real Switch 1 (0.2 s a file at 1.5 MB/s, 2026-12-29), and more where the Wi-Fi is faster
    file_cost = 512 << 10

    def __init__(self, host, port, user="anonymous", password="", timeout=30.0):
        self.ftp = ConsoleFTP()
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

    def _read(self, read):
        """read(), which does one listing or RETR and can be done again from its start. A server may take the reset at
        the end (ConsoleFTP) for a broken transfer and answer 426 or the like: then this connection goes on without
        resets, and read() is called once more. A refusal before any data has nothing to do with that."""
        self.ftp.was_reset = False
        try:
            return read()
        except REFUSED as e:
            if not self.ftp.was_reset:
                raise
            self.ftp.resets = False
            self.note(f"a transfer ended with an error ({e}): asked again, and no more resets on this connection")
            return read()

    # remote metadata ------------------------------------------------------------------------
    def list_dir(self, rdir):
        """{name: (type, size, mtime or None)} via MLSD, or None if the folder is missing.
        Only with MLSD; without it, callers use stat()."""
        try:
            out = {}
            for name, facts in self._read(lambda: list(self.ftp.mlsd(rdir))):
                t = facts.get("type", "").lower()
                if t in ("cdir", "pdir") or name in (".", ".."):
                    continue
                size = int(facts["size"]) if "size" in facts else None
                mtime = _mtime_from_fact(facts["modify"]) if "modify" in facts else None
                out[name] = (t, size, mtime)
            return out
        except REFUSED as e:
            if isinstance(e, ftplib.error_temp) and not _none_there(e):
                raise
            # servers differ on a missing folder (450, 550, 501): it is missing if we can't enter it
            if not self._enter(rdir):
                return None
            raise

    def _enter(self, rdir):
        """Whether the folder is there (CWD)."""
        try:
            self.ftp.cwd(rdir)
        except REFUSED as e:
            if isinstance(e, ftplib.error_temp) and not _none_there(e):
                raise
            return False
        return True

    def stat(self, rpath):
        """(size, mtime or None) of a remote file via SIZE/MDTM, or None if missing."""
        if not self.has_size:
            return None
        try:
            size = self.ftp.size(rpath)
        except REFUSED as e:
            if _none_there(e):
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
        if not self._enter(rdir):
            self.ftp.mkd(rdir)
        self._dirs.add(rdir)

    def put(self, local, remote, mtime=None, on_bytes=None, replace=True):
        """Upload a file. It is sent as <remote>.part and renamed once it is whole, so a break never leaves a partial
        file under the real name (a partial seed file would be kept as the player's). The file it replaces is deleted
        just before the rename, because the console's file system refuses to rename onto an existing one: a break
        between the two leaves no file, and the next push sends it. A .part that a break left is overwritten then.
        replace=False: the card is thought to have no such file, so none is deleted (a command costs the console some
        27 ms, for 2,000 files; if there is one after all, the rename is refused). on_bytes(n) is called for each block
        sent."""
        with open(local, "rb") as f:
            self._store(f, remote, mtime, on_bytes, replace)

    def _store(self, f, remote, mtime=None, on_bytes=None, replace=True):
        remote = _abs(remote)
        self.ensure_dir(posixpath.dirname(remote))
        part = remote + ".part"
        self.ftp.storbinary(f"STOR {part}", f, callback=on_bytes and (lambda block: on_bytes(len(block))))
        if replace:
            try:
                self.ftp.delete(remote)
            except REFUSED as e:
                if not _none_there(e):   # none there (or it is open: then the rename is refused)
                    raise
        self.ftp.rename(part, remote)
        if mtime is not None and self.has_mfmt:
            try:
                self.ftp.voidcmd(f"MFMT {_fact_from_mtime(mtime)} {remote}")
            except REFUSED as e:
                self.has_mfmt = False
                self.note(f"MFMT failed ({e}): comparing mtimes as for a server without MFMT")

    def read_text(self, remote):
        """The text of a small remote file, or None if there is none; Unreadable if it is there, but refused."""
        remote = _abs(remote)
        can_tell = _can_tell(self)
        if can_tell and not self.exists(remote):
            return None

        def read():
            blocks = []
            self.ftp.retrbinary(f"RETR {remote}", blocks.append)
            return b"".join(blocks)

        try:
            data = self._read(read)
        except REFUSED as e:
            if not can_tell and _none_there(e):
                return None
            raise Unreadable(f"{remote}: {e}") from e
        return data.decode("utf-8", errors="replace")

    def write_text(self, remote, text, replace=True):
        """Write a small remote file, as put does."""
        self._store(io.BytesIO(text.encode("utf-8")), remote, replace=replace)

    def get(self, remote, local):
        remote = _abs(remote)
        parent = os.path.dirname(os.path.abspath(local))
        os.makedirs(parent, exist_ok=True)
        tmp = local + ".part"

        def read():
            with open(tmp, "wb") as f:
                self.ftp.retrbinary(f"RETR {remote}", f.write)

        try:
            self._read(read)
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

    def exists(self, rpath):
        """Whether a remote file is on the card: from its folder's MLSD listing, or SIZE without MLSD. False when the
        server has neither."""
        if self.has_mlsd:
            return posixpath.basename(rpath).casefold() in _names(self.list_dir(posixpath.dirname(rpath)))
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


def _names(listing):
    """The names in a listing (list_dir's, or None) for a look whether a file is there: casefolded, because the card's
    file system ignores the case and a listing doesn't."""
    return {name.casefold() for name in listing or {}}


def _can_tell(conn):
    """Whether the server can say that a file is not there."""
    return conn.has_mlsd or conn.has_size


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
MAX_CARDS = 8   # that .pushed.json remembers: it is written anew after each file, and each card adds some 260 kB
CARD_ID = "/ff7-recomp-nx/card-id.txt"   # on the card: which card this is, and that nobody else wrote to it since


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


class Pushed:
    """<out>/.pushed.json: {"card:<id>": {"<remote path>": "<sha256>"}}, what was last pushed to each card, over FTP or
    into a folder (open_pushed; up to 0.2.2 the key was the way to the card: "<host>:<port>" or "folder:<path>").
    A file is skipped only when the card holds a file of the same size and its sha256 is the one recorded here.
    An entry is written (atomically) after that file's upload succeeded, and the one it replaces is dropped before the
    upload; a corrupt file counts as empty. The cards stand in the order of their use, and only the last MAX_CARDS stay:
    a forgotten one is sent whole again."""

    def __init__(self, out, key, log=print):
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
        self.use(key)

    def knows(self, key):
        return isinstance(self._all.get(key), dict)

    def use(self, key, entries=None):
        """From now on the entries are key's: those given, else the ones it has. A card is the newest then, and those
        that are too many go; not for an address, before it is known which card is in use. Returns whether another one
        was the newest."""
        self.key = key
        if entries is None:
            entries = self._all[key] if self.knows(key) else {}
        moved = next(reversed(self._all), None) != key
        self._all.pop(key, None)
        self._all[key] = self.entries = entries
        if key.startswith("card:"):
            for old in [k for k in self._all if k.startswith("card:")][:-MAX_CARDS]:
                del self._all[old]
        return moved

    def drop_addresses(self):
        """Forget the entries under every address; returns whether there were any. 0.2.2 makes them, and doesn't say on
        which card: two addresses may be one card, and it may be one that has an id by now. So of every card's entries,
        and of an address's own (self.entries, for a card that gets its id now), only those stay that all the addresses
        have, with the same hash."""
        gone = [self._all.pop(key) for key in list(self._all) if not key.startswith("card:")]
        gone = [entries for entries in gone if entries and isinstance(entries, dict)]
        cards = [entries for entries in self._all.values() if isinstance(entries, dict)]
        for known in cards + gone:
            for rpath in [p for p, sha in known.items() if any(entries.get(p) != sha for entries in gone)]:
                del known[rpath]
        return bool(gone)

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
        self.save()

    def forget(self, rpath):
        """Before rpath is replaced: if the push breaks off after that and before record(), the old entry would say the
        card has the old file, and a build that has it again would skip it."""
        if self.entries.pop(rpath, None) is not None:
            self.save()

    def save(self):
        tmp = self.path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self._all, f, indent=1)   # not sorted: the order says which card is the newest
        os.replace(tmp, self.path)


def open_pushed(conn, out, address_key, log=print):
    """The Pushed for the card behind conn, known by the id in its CARD_ID file: the same card at a new address, or in
    the PC's reader after Wi-Fi, is sent nothing again.
    - An id this out folder knows: its entries, less those that 0.2.2 may have made untrue (drop_addresses).
    - An id it doesn't know, one that can't be read, or only the .part of one (a push broke off while it replaced the
      id): another PC or build folder wrote to the card. Nothing recorded here holds, and the card gets a new id, so
      that the other one sees the same.
    - No id: the entries under address_key ("<host>:<port>" or "folder:<path>", as up to 0.2.2), less those that
      another address's contradict (drop_addresses), moved to a new id.
    None of the three leaves entries under any address: they may be of this card too, reached another way, and older.
    Each write comes before what relies on it, so that a break makes the next push send too much, never too little."""
    pushed = Pushed(out, address_key, log=log)
    there = True
    try:
        text = conn.read_text(CARD_ID)
        there = text is not None or not _can_tell(conn)
        ident = (text or "").strip()
        unknown = re.fullmatch("[0-9a-f]{32}", ident) is not None or conn.exists(CARD_ID + ".part")
    except Unreadable:
        ident, unknown = "", True
    old = pushed.entries
    dropped = pushed.drop_addresses()
    if pushed.knows("card:" + ident):
        if pushed.use("card:" + ident) or dropped:
            pushed.save()
        return pushed
    if unknown:
        log("push: the card may hold files of another computer or build folder: every file is sent")
        # the addresses' entries go on disk too, before the card's id does: a break between its delete and rename leaves
        # a card without an id, which must not get them, whichever way the next push goes
        old = {}
        if dropped:
            pushed.save()
    ident = uuid.uuid4().hex
    # first on the card, and only then the entries: a break between the two leaves an id that nobody knows
    conn.write_text(CARD_ID, ident + "\n", replace=there)
    pushed.use("card:" + ident, old)
    pushed.save()
    return pushed


@dataclass
class SyncReport:
    uploaded: int = 0
    skipped: int = 0   # unchanged on the card
    kept: int = 0      # seed-only files that were already on the card

    def __add__(self, other):
        return SyncReport(self.uploaded + other.uploaded, self.skipped + other.skipped, self.kept + other.kept)


def sync(conn, localdir, remotedir, seed_only=False, force=False, pushed=None, on_bytes=None):
    """Upload the files under localdir that are new or changed. With seed_only, a file already on the card is kept
    (said per file); with force, every file is uploaded. With pushed (a Pushed), a file is skipped only when its size on
    the card is equal and its sha256 is what was last pushed; otherwise (no pushed) size and mtime decide.
    on_bytes(n) is called for each block sent, and with conn.file_cost once each file is there; for a file that is
    skipped or kept, on_bytes(n, found=True) with both at once.
    Returns a SyncReport."""
    if not os.path.isdir(localdir):
        raise FtpToolError(f"{localdir}: not a folder")
    remotedir = _abs(remotedir)
    if seed_only and not _can_tell(conn):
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
        names = _names(listing)
        for name in sorted(filenames):
            lpath = os.path.join(dirpath, name)
            st = os.stat(lpath)
            rpath = posixpath.join(rdir, name)
            if seed_only and not force:
                if name.casefold() in names if conn.has_mlsd else conn.exists(rpath):
                    rep.kept += 1
                    print(f"kept {rpath} (seed-only: already on the card)")
                    if on_bytes:
                        on_bytes(st.st_size + conn.file_cost, found=True)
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
                if on_bytes:
                    on_bytes(st.st_size + conn.file_cost, found=True)
                continue
            if pushed is not None:
                pushed.forget(rpath)
            # nothing to delete if the card has none; and never a seed file, which would be the player's own by mistake
            there = name.casefold() in names if conn.has_mlsd else remote is not None or not conn.has_size
            conn.put(lpath, rpath, mtime=st.st_mtime, on_bytes=on_bytes, replace=there and (force or not seed_only))
            if pushed is not None:
                pushed.record(rpath, lpath)
            if on_bytes:
                on_bytes(conn.file_cost)
            rep.uploaded += 1
            print(f"put {rpath} ({st.st_size} bytes)")
    print(f"sync {localdir} -> {remotedir}: {rep.uploaded} uploaded, {rep.skipped} unchanged"
          + (f", {rep.kept} kept" if seed_only else ""))
    return rep


def mv(conn, src, dst):
    conn.mv(src, dst)
    print(f"mv {_abs(src)} -> {_abs(dst)}")


def push_out(conn, out, pushed, reseed=False, on_progress=None):
    """The push's rules, for any conn (a console's Conn, or sdcopy's folder): out/sd/ to the SD card's root, then
    out/sd-seed/ seed-only (written only where absent on the card; reseed overwrites them); a file is skipped when
    pushed (a Pushed) says the card has it. on_progress(done, total): bytes and conn.file_cost for each file, where a
    skipped or kept one counts whole, and with found= is told apart (util.Progress). Returns the two SyncReports
    summed."""
    sd, seed = os.path.join(out, "sd"), os.path.join(out, "sd-seed")
    on_bytes = None
    if on_progress:
        on_bytes = Progress((os.stat(os.path.join(dirpath, name)).st_size + conn.file_cost for folder in (sd, seed)
                             for dirpath, _, filenames in os.walk(folder) for name in filenames), on_progress).add
    rep = sync(conn, sd, "/", pushed=pushed, on_bytes=on_bytes)
    if os.path.isdir(seed):
        if reseed:
            print("push: --reseed: the card's seed files are overwritten")
        rep = rep + sync(conn, seed, "/", seed_only=not reseed, force=reseed, pushed=pushed, on_bytes=on_bytes)
    else:
        print(f"push: no {seed} folder: no seed files pushed")
    return rep


def check_staged(out):
    """FtpToolError unless out/sd is a folder."""
    sd = os.path.join(out, "sd")
    if not os.path.isdir(sd):
        raise FtpToolError(f"nothing staged: {sd} is not a folder (run stage first)")


def _reason(e):
    """What the player is told of an error of the connection (as ff7nx_build tells one that comes later)."""
    if isinstance(e, EOFError):
        return "the FTP server closed the connection"
    return str(getattr(e, "strerror", None) or e)


def push(out, host, port=DEFAULT_PORT, reseed=False, on_progress=None):
    """out/sd/ and out/sd-seed/ to the console's SD card root over FTP (push_out). Returns the SyncReport.
    ConnectFailed when the console can't be reached or refuses the login; a later failure keeps its own type."""
    check_staged(out)
    try:
        conn = connect(host, port)
    except ftplib.all_errors as e:
        raise ConnectFailed(_reason(e)) from e
    with conn:
        pushed = open_pushed(conn, out, f"{host}:{port}", log=print)
        return push_out(conn, out, pushed, reseed=reseed, on_progress=on_progress)
