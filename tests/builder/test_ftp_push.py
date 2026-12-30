"""builder/ff7nx/ftp.py push(): files are skipped by content (.pushed.json), not by size and date; a push that breaks
off leaves no half file and is repaired by the next one; a card is known by its id, not by the console's address."""
import contextlib
import ftplib
import hashlib
import json
import logging
import os
import re
import shutil
import socket
import threading

import pytest

pytest.importorskip("pyftpdlib")
from pyftpdlib.authorizers import DummyAuthorizer  # noqa: E402
from pyftpdlib.handlers import DTPHandler, FTPHandler  # noqa: E402
from pyftpdlib.ioloop import IOLoop  # noqa: E402
from pyftpdlib.servers import FTPServer  # noqa: E402

from ff7nx import ftp, sdcopy  # noqa: E402

logging.getLogger("pyftpdlib").setLevel(logging.WARNING)
pytestmark = pytest.mark.filterwarnings("ignore:write permissions assigned to anonymous user",
                                        "ignore::DeprecationWarning:pyftpdlib.handlers.ftp.control")

ID = "/ff7-recomp-nx/card-id.txt"


SENDS = ("MLSD", "NLST", "LIST", "RETR")   # the commands whose data the server sends


def how_closed(sock, flags=0):
    """How the client closed its side: "reset", "closed", or None if it hasn't yet."""
    try:
        return None if sock.recv(1, flags) else "closed"
    except ConnectionResetError:
        return "reset"
    except (BlockingIOError, TimeoutError):
        return None


class Data(DTPHandler):
    ac_in_buffer_size = 1024   # so that a cut comes near its byte
    client = None   # how_closed, of a STOR

    def close(self):
        if not self._closed and self.transfer_finished:
            console = self.cmd_channel.console
            if not self.receive:   # the server closes first; the client's answer to that is what matters
                self.socket.shutdown(socket.SHUT_WR)
                self.socket.settimeout(5)
                self.client = how_closed(self.socket)
            console.ends.append((self.cmd, self.client))
            if self.client == "reset" and console.dislikes_resets:
                self._resp = ("426 Connection closed; transfer aborted.", logging.getLogger("pyftpdlib").debug)
        super().close()

    def handle_read(self):
        self.client = how_closed(self.socket, socket.MSG_PEEK)
        super().handle_read()
        cut = self.cmd_channel.console.cut
        if cut is not None and self.tot_bytes_received >= cut:
            self.cmd_channel.close()   # and this data connection with it

    handle_read_event = handle_read


class Handler(FTPHandler):
    """The console's ftpd: no MFMT (its files' mtimes are the upload times), a missing file is 450 to RETR and 550 to
    the rest, and a rename onto an existing file is refused, as the console's file system does."""
    proto_cmds = {k: v for k, v in FTPHandler.proto_cmds.items() if k != "MFMT"}
    dtp_handler = Data
    console = None

    def process_command(self, cmd, *args, **kw):
        c = self.console
        path = args[0] if args else ""
        if path.startswith(c.root):
            path = path[len(c.root):].replace(os.sep, "/") or "/"
        c.log.append((cmd, path))
        how = c.fault(cmd, path) if c.fault else None
        if how == "drop":   # the connection goes before the console does it
            return self.close()
        if how == "refuse":
            return self.respond("550 refused by the test")
        if cmd in SENDS + ("STOR",) and c.sockets is not None:
            if len([e for e in c.ends if e[0] in SENDS and e[1] != "reset"]) >= c.sockets:
                return   # no "150", as the console with its sockets in TIME_WAIT
        super().process_command(cmd, *args, **kw)

    def ftp_RETR(self, path):
        if not os.path.lexists(path):
            return self.respond("450 No such file or directory")
        return super().ftp_RETR(path)

    def ftp_RNTO(self, path):
        if os.path.lexists(path):
            return self.respond("550 File exists.")
        return super().ftp_RNTO(path)


class Console:
    """An FTP server on localhost over root. log: the commands it got, (command, path on the card). fault: None, or
    called with each command before it runs: "drop", "refuse" or None. cut: the bytes of a STOR after which
    the connection goes. ends: (command, "reset" or "closed") for each whole transfer, how the client closed its data
    connection. dislikes_resets: a reset gets 426. sockets: None, or how many data connections that the server closed
    first, without a reset from the client, it bears before it stands still."""

    def __init__(self, root):
        self.root = os.path.realpath(root)
        self.log, self.fault, self.cut = [], None, None
        self.ends, self.dislikes_resets, self.sockets = [], False, None
        auth = DummyAuthorizer()
        auth.add_anonymous(self.root, perm="elradfmwMT")
        self.srv = FTPServer(("127.0.0.1", 0), type("H", (Handler,), {"authorizer": auth, "console": self}),
                             ioloop=IOLoop())   # its own: the default one is shared by every server of the process
        self.port = self.srv.address[1]
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while not self.stop.is_set():
            self.srv.serve_forever(timeout=0.05, blocking=False, handle_exit=False)
        self.srv.close_all()

    def close(self):
        self.stop.set()
        self.thread.join(5)

    @contextlib.contextmanager
    def cut_after(self, n):
        self.cut = n
        try:
            yield
        finally:
            self.cut = None

    def once(self, cmd, path, how):
        """how happens at the first cmd of path, and never again."""
        def fault(c, p):
            if (c, p) == (cmd, path):
                self.fault = None
                return how
        self.fault = fault

    def push(self, out, **kw):
        return ftp.push(str(out), "127.0.0.1", self.port, **kw)


@pytest.fixture
def consoles():
    """consoles(root): a console whose card is root; more than one may share a card."""
    made = []

    def make(root):
        made.append(Console(str(root)))
        return made[-1]

    yield make
    for c in made:
        c.close()


@pytest.fixture
def console(tmp_path, consoles):
    (tmp_path / "card").mkdir()
    return consoles(tmp_path / "card")


@pytest.fixture
def card(tmp_path, console):
    return console.port, tmp_path / "card"


def make_out(tmp_path, data=b"AAAA"):
    out = tmp_path / "out"
    (out / "sd" / "app").mkdir(parents=True, exist_ok=True)
    (out / "sd" / "app" / "a.bin").write_bytes(data)
    return out


def test_push_uploads_same_size_changed_file(card, tmp_path):
    """B1: same size, the card's copy is newer, the content differs: uploaded."""
    port, root = card
    out = make_out(tmp_path)
    local = out / "sd" / "app" / "a.bin"
    os.utime(local, (1000000000, 1000000000))   # long ago: the card's copy is newer
    assert ftp.push(str(out), "127.0.0.1", port).uploaded == 1
    local.write_bytes(b"BBBB")
    os.utime(local, (1000000000, 1000000000))
    assert ftp.push(str(out), "127.0.0.1", port).uploaded == 1
    assert (root / "app" / "a.bin").read_bytes() == b"BBBB"


def test_push_skips_unchanged_by_hash(card, tmp_path):
    port, root = card
    out = make_out(tmp_path)
    assert ftp.push(str(out), "127.0.0.1", port).uploaded == 1
    rep = ftp.push(str(out), "127.0.0.1", port)
    assert (rep.uploaded, rep.skipped) == (0, 1)
    data = json.loads((out / ".pushed.json").read_text())
    key = "card:" + (root / "ff7-recomp-nx" / "card-id.txt").read_text().strip()
    assert list(data) == [key] and list(data[key]) == ["/app/a.bin"]
    # the card's copy replaced by one of the same size: the hash says it was pushed, the size says nothing
    # changed there, so skipped; a file that is gone from the card is uploaded again
    (root / "app" / "a.bin").unlink()
    assert ftp.push(str(out), "127.0.0.1", port).uploaded == 1


def test_push_corrupt_pushed_json_is_empty(card, tmp_path, capsys):
    port, root = card
    out = make_out(tmp_path)
    ftp.push(str(out), "127.0.0.1", port)
    (out / ".pushed.json").write_bytes(b"{not json")
    capsys.readouterr()
    assert ftp.push(str(out), "127.0.0.1", port).uploaded == 1
    assert capsys.readouterr().out.count(".pushed.json is unreadable") == 1
    assert json.loads((out / ".pushed.json").read_text())


def test_push_records_only_finished_uploads(card, tmp_path, monkeypatch):
    port, root = card
    out = make_out(tmp_path)
    (out / "sd" / "app" / "b.bin").write_bytes(b"BBBB")
    real = ftp.Conn.put

    def put(self, local, remote, **kw):
        if remote.endswith("b.bin"):
            raise ftp.FtpToolError("connection lost")
        return real(self, local, remote, **kw)

    monkeypatch.setattr(ftp.Conn, "put", put)
    with pytest.raises(ftp.FtpToolError):
        ftp.push(str(out), "127.0.0.1", port)
    data = json.loads((out / ".pushed.json").read_text())
    assert [list(entries) for entries in data.values()] == [["/app/a.bin"]]
    assert not (out / ".pushed.json.tmp").exists()


def test_sha256_streams_large_file(tmp_path):
    p = tmp_path / "big"
    p.write_bytes(b"x" * (3 << 20) + b"y")
    import hashlib
    assert ftp.sha256_file(str(p)) == hashlib.sha256(p.read_bytes()).hexdigest()


# ---- a push that breaks off

def fill(folder, files):
    for rel, data in files.items():
        p = folder.joinpath(*rel.split("/"))
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)


def files_of(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def new_out(folder, sd, seed=None):
    fill(folder / "sd", sd)
    fill(folder / "sd-seed", seed or {})
    return folder


def pushed(out):
    return json.loads((out / ".pushed.json").read_text())


def card_id(root):
    return (root / "ff7-recomp-nx" / "card-id.txt").read_text().strip()


BOOSTERS = "ff7-recomp-nx/boosters.txt"
TOML = "ff7-recomp-nx/game/FFNx.toml"


@pytest.mark.parametrize("where", ["sd", "seed"])
def test_a_cut_upload_leaves_no_file_under_its_name(console, card, tmp_path, where):
    root = card[1]
    big = {BOOSTERS: b"x" * 100_000}
    out = new_out(tmp_path / "out", {"app/a.bin": b"A"} if where == "seed" else big, big if where == "seed" else None)
    with console.cut_after(5_000), pytest.raises(ftplib.all_errors):
        console.push(out)
    assert BOOSTERS not in files_of(root)
    assert 0 < len(files_of(root)[BOOSTERS + ".part"]) < 100_000
    console.push(out)
    assert files_of(root)[BOOSTERS] == b"x" * 100_000
    assert not [n for n in files_of(root) if n.endswith(".part")]


def test_a_cut_update_leaves_the_old_file(console, card, tmp_path):
    root = card[1]
    out = new_out(tmp_path / "out", {"app/a.bin": b"1" * 100_000})
    console.push(out)
    fill(out / "sd", {"app/a.bin": b"2" * 100_000})
    with console.cut_after(5_000), pytest.raises(ftplib.all_errors):
        console.push(out)
    assert files_of(root)["app/a.bin"] == b"1" * 100_000
    assert console.push(out).uploaded == 1
    assert files_of(root)["app/a.bin"] == b"2" * 100_000


def test_put_sends_part_then_deletes_then_renames(console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"}, {TOML: b"ours"})
    fill(card[1], {TOML: b"theirs"})
    console.push(out)
    console.log.clear()
    fill(out / "sd", {"app/a.bin": b"2"})
    console.push(out, reseed=True)
    for path in ("/app/a.bin", "/" + TOML):
        assert [c for c in console.log if c[1].startswith(path)] == [
            ("STOR", path + ".part"), ("DELE", path), ("RNFR", path + ".part"), ("RNTO", path)]
    assert files_of(card[1])[TOML] == b"ours"


def test_a_break_between_delete_and_rename_is_repaired(console, card, tmp_path):
    root = card[1]
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"}, {TOML: b"ours"})
    console.push(out)
    fill(out / "sd", {"app/a.bin": b"2"})
    console.once("RNTO", "/app/a.bin", "refuse")
    with pytest.raises(ftplib.error_perm):
        console.push(out)
    assert "app/a.bin" not in files_of(root)
    assert console.push(out).uploaded == 1
    assert files_of(root)["app/a.bin"] == b"2"
    # the same with --reseed: the next push, without it, puts the builder's file there
    console.once("RNTO", "/" + TOML, "drop")
    with pytest.raises(ftplib.all_errors):
        console.push(out, reseed=True)
    assert TOML not in files_of(root)
    assert console.push(out).uploaded == 1
    assert files_of(root)[TOML] == b"ours"


def test_only_a_file_that_is_there_is_deleted(console, card, tmp_path):
    """Each command costs the console some 27 ms, and a first push has 2,000 files."""
    out = new_out(tmp_path / "out", {"app/a.bin": b"1", "ff7-recomp-nx/b.bin": b"1"}, {TOML: b"ours"})
    assert console.push(out).uploaded == 3
    assert not [c for c in console.log if c[0] == "DELE"]
    fill(out / "sd", {"app/a.bin": b"2", "app/new.bin": b"2"})
    assert console.push(out).uploaded == 2
    assert [c for c in console.log if c[0] == "DELE"] == [("DELE", "/app/a.bin")]
    (card[1] / TOML).unlink()
    assert console.push(out, reseed=True).uploaded == 1
    assert len([c for c in console.log if c[0] == "DELE"]) == 1


def test_a_file_that_only_looked_absent(console, card, tmp_path):
    """The folder's listing is refused for a moment: the rename onto the file that is there is refused, the push fails,
    and the next one replaces the file."""
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"})
    console.push(out)
    fill(out / "sd", {"app/a.bin": b"2"})
    fault = {"MLSD": "refuse", "CWD": "refuse"}
    console.fault = lambda cmd, path: fault.pop(cmd, None) if path == "/app" else None
    with pytest.raises(ftplib.error_perm):
        console.push(out)
    assert not fault and files_of(card[1])["app/a.bin"] == b"1"
    console.fault = None
    assert console.push(out).uploaded == 1
    assert files_of(card[1])["app/a.bin"] == b"2"


@pytest.mark.parametrize("way", ["ftp", "folder"])
def test_a_name_in_another_case_is_the_same_file(tmp_path, monkeypatch, way):
    """The card's file system ignores the case, a listing doesn't: a file that is there as A.BIN is replaced, not taken
    for absent (the rename would be refused each time), and the player's ffnx.toml is kept."""
    b = Breaks(tmp_path, monkeypatch, way)
    new_out(b.out, {"app/a.bin": b"2"}, {TOML: b"ours"})
    fill(b.card, {"app/A.BIN": b"1", TOML.lower(): b"theirs"})
    said = []
    put = (ftp.Conn if way == "ftp" else sdcopy.FolderConn).put
    monkeypatch.setattr(ftp.Conn if way == "ftp" else sdcopy.FolderConn, "put",
                        lambda self, local, remote, **kw: (said.append((remote, kw["replace"])),
                                                           put(self, local, remote, **kw)))
    rep = b.go()
    assert (rep.uploaded, rep.kept) == (1, 1) and said == [("/app/a.bin", True)]


def test_an_open_file_is_left_as_it_is(console, card, tmp_path):
    """The console refuses to delete an open file: the push fails, and the file is whole."""
    root = card[1]
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"})
    console.push(out)
    fill(out / "sd", {"app/a.bin": b"2"})
    console.once("DELE", "/app/a.bin", "refuse")
    with pytest.raises(ftplib.error_perm):
        console.push(out)
    assert files_of(root)["app/a.bin"] == b"1"
    assert console.push(out).uploaded == 1


def test_player_settings_are_never_deleted(console, card, tmp_path):
    root = card[1]
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"}, {TOML: b"ours", BOOSTERS: b"ours"})
    fill(root, {TOML: b"theirs"})
    rep = console.push(out)
    assert (rep.uploaded, rep.kept) == (2, 1)
    assert files_of(root)[TOML] == b"theirs"
    assert not [c for c in console.log if c[1].startswith("/" + TOML)]
    assert ("DELE", "/" + BOOSTERS) not in console.log   # none on the card: nothing to delete


def test_player_settings_survive_a_folder_the_console_does_not_show(console, card, tmp_path):
    """The console says 550 to the folder's listing (a card that fails for a moment), so its settings look absent:
    they are not deleted, and the console refuses the rename onto them."""
    root = card[1]
    out = new_out(tmp_path / "out", {"ff7-recomp-nx/a.bin": b"1"}, {BOOSTERS: b"ours"})
    fill(root, {BOOSTERS: b"theirs"})
    refused = []

    def fault(cmd, path):
        # from the last file of sd/ on: the seed files' own look at the folder
        if path == "/ff7-recomp-nx" and cmd in ("MLSD", "CWD") and ("STOR", "/ff7-recomp-nx/a.bin.part") in console.log:
            refused.append(cmd)
            return "refuse"

    console.fault = fault
    with pytest.raises(ftplib.error_perm):
        console.push(out)
    assert refused == ["MLSD", "CWD"]
    console.fault = None
    assert files_of(root)[BOOSTERS] == b"theirs"
    assert console.push(out).kept == 1


# ---- the card's id

def test_new_address_sends_nothing_again(consoles, console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1", "app/b.bin": b"2"}, {TOML: b"ours"})
    assert console.push(out).uploaded == 3
    was = card_id(card[1])
    assert re.fullmatch("[0-9a-f]{32}", was)
    other = consoles(card[1])
    assert other.port != console.port
    rep = other.push(out)
    assert (rep.uploaded, rep.skipped, rep.kept) == (0, 2, 1)
    assert card_id(card[1]) == was and list(pushed(out)) == ["card:" + was]


def test_wifi_after_sd_sends_nothing_again(console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"}, {TOML: b"ours"})
    assert sdcopy.install_to(str(out), str(card[1]), False, lambda m: None).uploaded == 2
    rep = console.push(out)
    assert (rep.uploaded, rep.skipped, rep.kept) == (0, 1, 1)
    rep = sdcopy.install_to(str(out), str(card[1]), False, lambda m: None)
    assert (rep.uploaded, rep.skipped, rep.kept) == (0, 1, 1)


def test_a_card_another_pc_wrote_is_sent_whole(console, card, tmp_path):
    a = new_out(tmp_path / "a", {"app/a.bin": b"1", "app/b.bin": b"1"})
    b = new_out(tmp_path / "b", {"app/a.bin": b"2", "app/b.bin": b"2"})
    ids = []
    for out in (a, b, a):
        assert console.push(out).uploaded == 2
        ids.append(card_id(card[1]))
        assert files_of(card[1])["app/a.bin"] == (out / "sd" / "app" / "a.bin").read_bytes()
    assert len(set(ids)) == 3


@pytest.mark.parametrize("on_card", [None, b"", b"0123", b"g" * 32, b"\xff\xfe" * 16])
def test_a_card_without_id_keeps_todays_entries(console, card, tmp_path, on_card):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"})
    fill(card[1], {"app/a.bin": b"1", **({} if on_card is None else {ID[1:]: on_card})})
    entries = {"/app/a.bin": ftp.sha256_file(str(out / "sd" / "app" / "a.bin"))}
    (out / ".pushed.json").write_text(json.dumps({f"127.0.0.1:{console.port}": entries,
                                                    "192.0.2.20:5000": entries, "folder:/x": {}}))
    rep = console.push(out)
    assert (rep.uploaded, rep.skipped) == (0, 1)
    # another address's entries go: later they would look like what 0.2.2 wrote since
    assert pushed(out) == {"card:" + card_id(card[1]): entries}
    assert console.push(out).uploaded == 0


def test_the_id_is_the_first_file_written(console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"})
    recorded = []

    def fault(cmd, path):
        if cmd in ("RNTO", "STOR"):
            recorded.append(list(pushed(out)) if (out / ".pushed.json").exists() else None)

    console.fault = fault
    console.push(out)
    # the id is on the card before the entries are saved under it, and those before any other file goes
    ident = "card:" + card_id(card[1])
    assert recorded == [None, None, [ident], [ident]]
    assert [p for c, p in console.log if c == "STOR"] == [ID + ".part", "/app/a.bin.part"]


def test_read_and_write_text(card, tmp_path):
    for conn in (ftp.connect("127.0.0.1", card[0]), sdcopy.FolderConn(str(card[1]))):
        assert conn.read_text("/x/none.txt") is None
        conn.write_text("/x/t.txt", "one\n")
        conn.write_text("/x/t.txt", "Zw\u00f6lf\n")
        assert conn.read_text("/x/t.txt") == "Zw\u00f6lf\n"
        assert files_of(card[1]) == {"x/t.txt": "Zw\u00f6lf\n".encode()}
        (card[1] / "x" / "t.txt").unlink()
        if isinstance(conn, ftp.Conn):
            conn.close()


# ---- the console's few sockets

def test_only_what_the_server_sends_ends_with_a_reset(console, card, tmp_path):
    big = os.urandom(3_000_000)
    out = new_out(tmp_path / "out", {"app/a.bin": big, "app/empty": b""}, {TOML: b"ours"})
    console.push(out)
    console.push(out)   # this one reads the card's id
    with ftp.connect("127.0.0.1", console.port) as conn:
        conn.get("/app/a.bin", str(tmp_path / "back"))
        conn.ftp.retrlines("LIST /app", lambda line: None)
        conn.ftp.nlst("/app")
    assert (tmp_path / "back").read_bytes() == files_of(card[1])["app/a.bin"] == big
    assert {cmd for cmd, _ in console.ends} == {"STOR", *SENDS}
    assert {(cmd, how) for cmd, how in console.ends} == {("STOR", "closed"), *((cmd, "reset") for cmd in SENDS)}


def test_a_push_of_many_folders_does_not_use_up_the_consoles_sockets(console, card, tmp_path, monkeypatch):
    monkeypatch.setattr(ftp, "connect", lambda host, port: ftp.Conn(host, port, timeout=2))
    console.sockets = 7
    out = new_out(tmp_path / "out", {f"app/{n}/a.bin": b"1" for n in range(20)})
    assert console.push(out).uploaded == 20
    assert console.push(out).skipped == 20


def test_a_server_that_dislikes_resets_gets_a_whole_push(console, card, tmp_path):
    console.dislikes_resets = True
    out = new_out(tmp_path / "out", {"app/a.bin": b"1", "app/b.bin": b"2"}, {TOML: b"ours"})
    fill(card[1], {TOML: b"theirs"})
    for uploaded in (2, 0):
        console.ends.clear()
        rep = console.push(out)
        assert (rep.uploaded, rep.kept) == (uploaded, 1)
        # one reset for each connection: the listing is asked again, and the rest goes without
        assert [how for _, how in console.ends].count("reset") == 1 and console.ends[0] == ("MLSD", "reset")
    assert files_of(card[1]).items() >= {"app/a.bin": b"1", "app/b.bin": b"2", TOML: b"theirs"}.items()


def test_a_read_is_repeated_whole_without_a_reset(console, card, tmp_path):
    console.dislikes_resets = True
    fill(card[1], {"t.txt": b"text", "a.bin": b"x" * 100_000})
    with ftp.connect("127.0.0.1", console.port) as conn:
        conn.has_mlsd = False   # so that the read is the first transfer
        assert conn.read_text("/t.txt") == "text"
    with ftp.connect("127.0.0.1", console.port) as conn:
        conn.get("/a.bin", str(tmp_path / "back"))
    assert (tmp_path / "back").read_bytes() == b"x" * 100_000
    assert console.ends == [("RETR", "reset"), ("RETR", "closed")] * 2


def test_a_refusal_before_the_data_does_not_end_the_resets(console, card):
    with ftp.connect("127.0.0.1", console.port) as conn:
        assert conn.list_dir("/none") is None
        assert conn.list_dir("/") == {}
    assert [c for c in console.log if c[0] == "MLSD"] == [("MLSD", "/none"), ("MLSD", "/")]
    assert console.ends == [("MLSD", "reset")]


# ---- a break at every point there is

class FolderFTP:
    """ftplib.FTP over a folder, without sockets (a real server for each point below would use up the PC's ports): what
    Conn calls, answered as sys-ftpd on a Switch 1 does. Each call that changes or reads the card is one step; the
    connection goes at step break_at: "before" it is done, "half" way through (a STOR's file is cut), or "after",
    before the PC hears of it."""
    root = None
    steps, break_at, how, gone = [], None, "before", False
    has = ("MDTM", "MLST Type*;Size*;Modify*;Perm*;UNIX.mode*;", "PASV", "SIZE", "TVFS", "UTF8")
    codes = {"RETR": 450, "RNFR": 450}   # what a missing file or folder gets, by command. Any other: other_code
    other_code = 550
    listed = staticmethod(lambda name: name)   # how a listing spells a name
    types = True            # whether MLSD says what is a file (the fact is optional)
    unreadable = ()         # paths whose RETR is refused although they are there

    def __init__(self):
        type(self).gone = False

    def path(self, p):
        return os.path.join(self.root, *[x for x in p.split("/") if x])

    @contextlib.contextmanager
    def step(self, *what):
        cls = type(self)
        if cls.gone:
            raise EOFError
        cls.steps.append(what)
        here = len(cls.steps) - 1 == cls.break_at
        if here and cls.how == "before":
            cls.gone = True
            raise EOFError
        try:
            yield here
        finally:   # also when the answer lost is a refusal
            if here:
                cls.gone = True
                raise EOFError

    def missing(self, cmd, p):
        code = self.codes.get(cmd, self.other_code)
        if not os.path.lexists(self.path(p)) or (cmd == "RETR" and p in self.unreadable):
            raise (ftplib.error_temp if code < 500 else ftplib.error_perm)(f"{code} No such file or directory")

    def connect(self, host, port, timeout): pass
    def login(self, user, password): pass
    def set_pasv(self, on): pass
    def voidcmd(self, cmd): return "213 20260101000000" if cmd.startswith("MDTM ") else "200 ok"
    def sendcmd(self, cmd): return "\n".join(["211-Extensions:", *(" " + f for f in self.has), "211 End"])
    def quit(self): pass
    def close(self): pass

    def cwd(self, p):
        with self.step("CWD", p):
            self.missing("CWD", p)

    def size(self, p):
        with self.step("SIZE", p):
            self.missing("SIZE", p)
            return os.path.getsize(self.path(p))

    def mkd(self, p):
        with self.step("MKD", p):
            os.mkdir(self.path(p))

    def mlsd(self, p):
        with self.step("MLSD", p):
            self.missing("MLSD", p)
            here = (p, {"type": "cdir", "modify": "20260101000000"})   # the folder itself, under its full path
            facts = [here] + [(self.listed(e.name), {"type": "dir" if e.is_dir() else "file",
                                                     "size": str(e.stat().st_size), "modify": "20260101000000"})
                              for e in os.scandir(self.path(p))]
            return facts if self.types else [(n, {k: v for k, v in f.items() if k != "type"}) for n, f in facts]

    def storbinary(self, cmd, f, callback=None):
        with self.step(*cmd.split(" ")) as here:
            data = f.read()
            if here and self.how == "half":
                data = data[:len(data) // 2]
            with open(self.path(cmd.split(" ")[1]), "wb") as t:
                t.write(data)

    def retrbinary(self, cmd, callback):
        with self.step(*cmd.split(" ")):
            self.missing(*cmd.split(" "))
            with open(self.path(cmd.split(" ")[1]), "rb") as f:
                callback(f.read())

    def delete(self, p):
        with self.step("DELE", p):
            self.missing("DELE", p)
            os.remove(self.path(p))

    def rename(self, a, b):
        with self.step("RNTO", b):
            self.missing("RNFR", a)
            if os.path.lexists(self.path(b)):
                raise ftplib.error_perm("550 failed to rename file/directory")
            os.rename(self.path(a), self.path(b))


V1 = {"app/a.bin": b"1111", "ff7-recomp-nx/b.bin": b"1111"}
V2 = {"app/a.bin": b"2222", "ff7-recomp-nx/b.bin": b"2222"}   # the same sizes: only the content tells
SEED = {TOML: b"ours", BOOSTERS: b"ours"}


class Breaks:
    """A card, two out folders, and pushes ("ftp", over FolderFTP) or copies ("folder") to it."""

    def __init__(self, tmp_path, monkeypatch, way):
        self.card, self.out, self.other = (tmp_path / n for n in ("card", "out", "other"))
        self.way = way
        self.ftp = type("FTP", (FolderFTP,), {"root": str(self.card), "steps": []})
        monkeypatch.setattr(ftp, "ConsoleFTP", self.ftp)

    def go(self, out=None, way=None):
        out = str(out or self.out)
        if (way or self.way) == "folder":
            return sdcopy.install_to(out, str(self.card), False, lambda m: None)
        return ftp.push(out, "192.0.2.20", 5000)

    def by_0_2_2(self, *ways, build=V1):
        """0.2.2's entries for build, under the addresses of ways."""
        out = self.out
        address = {"folder": "folder:" + sdcopy._key(str(self.card)), "ftp": "192.0.2.20:5000"}
        now = pushed(out) if (out / ".pushed.json").exists() else {}
        for way in ways:
            now[address[way]] = {"/" + n: hashlib.sha256(data).hexdigest() for n, data in build.items()}
        (out / ".pushed.json").write_text(json.dumps(now))

    def start(self, kind):
        """Before the push that breaks: the card holds the player's FFNx.toml and no boosters.txt."""
        for d in (self.card, self.out, self.other):
            shutil.rmtree(d, ignore_errors=True)
        self.card.mkdir()
        fill(self.card, {TOML: b"theirs"})
        new_out(self.out, V1, SEED)
        if kind == "update":         # this PC's card, and a new build
            self.go()
            (self.card / BOOSTERS).unlink()
            fill(self.out / "sd", V2)
        elif kind == "no id":        # written by 0.2.2, both ways, and a new build
            fill(self.card, V1)
            self.by_0_2_2("ftp", "folder")
            fill(self.out / "sd", V2)
        elif kind == "no id, two builds":   # written by 0.2.2, each way another build
            fill(self.card, V2)
            self.by_0_2_2(self.way)
            self.by_0_2_2("folder" if self.way == "ftp" else "ftp", build=V2)
        elif kind == "another pc":   # what 0.2.2 recorded here, both ways, is not what another PC put there since
            self.go(new_out(self.other, V2))
            self.by_0_2_2("ftp", "folder")
        elif kind == "back to 0.2.2":   # it put its older build on a card with an id, and recorded that its own way
            fill(self.out / "sd", V2)
            self.go()
            (self.card / BOOSTERS).unlink()
            fill(self.card, V1)
            self.by_0_2_2(self.way)

    def check(self, build, way):
        """After the break: whole files only, the player's own untouched. The next push of build, unbroken and by way,
        puts all of it on the card, and the one after has nothing to send."""
        now = files_of(self.card)
        for name in V1:
            assert now.get(name) in (None, V1[name], V2[name])
        assert now[TOML] == b"theirs" and now.get(BOOSTERS) in (None, b"ours")
        assert now.get(ID[1:]) is None or re.fullmatch(b"[0-9a-f]{32}\n", now[ID[1:]])
        fill(self.out / "sd", build)
        self.go(way=way)
        now = files_of(self.card)
        ident = now.pop(ID[1:]).decode().strip()
        assert now == {**build, TOML: b"theirs", BOOSTERS: b"ours"}
        assert set(pushed(self.out)["card:" + ident]) >= {"/" + n for n in V1}
        assert self.go(way=way).uploaded == 0
        assert self.go().uploaded == 0


KINDS = ["empty", "update", "no id", "no id, two builds", "another pc", "back to 0.2.2"]


@pytest.mark.parametrize("build", [V1, V2], ids=["older build next", "same build next"])
@pytest.mark.parametrize("then", ["ftp", "folder"])
@pytest.mark.parametrize("how", ["before", "half", "after"])
@pytest.mark.parametrize("kind", KINDS)
def test_a_lost_connection_at_any_step(tmp_path, monkeypatch, kind, how, then, build):
    b = Breaks(tmp_path, monkeypatch, "ftp")
    n = 0
    while True:
        b.start(kind)
        b.ftp.steps, b.ftp.break_at, b.ftp.how = [], n, how
        with contextlib.suppress(EOFError):
            b.go()
        steps, b.ftp.break_at = b.ftp.steps, None
        if len(steps) <= n:   # the push was over before step n
            break
        assert b.ftp.gone
        assert not [s for s in steps if s[1].startswith("/" + TOML)], steps
        b.check(build, then)
        n += 1
    assert n > 15, steps


@pytest.mark.parametrize("build", [V1, V2], ids=["older build next", "same build next"])
@pytest.mark.parametrize("after", [False, True], ids=["before", "after"])
@pytest.mark.parametrize("then", ["ftp", "folder"])
@pytest.mark.parametrize("way", ["ftp", "folder"])
@pytest.mark.parametrize("kind", KINDS)
def test_a_failure_at_any_rename_on_the_pc(tmp_path, monkeypatch, kind, way, then, after, build):
    """os.replace fails before or after its work: .pushed.json's own writes, and with a folder the card's files."""
    real = os.replace
    b = Breaks(tmp_path, monkeypatch, way)
    n = 0
    while True:
        b.start(kind)
        seen = []

        def replace(src, dst):
            seen.append(dst)
            if len(seen) == n + 1 and not after:
                raise OSError(5, "lost")
            real(src, dst)
            if len(seen) == n + 1:
                raise OSError(5, "lost")

        monkeypatch.setattr(os, "replace", replace)
        with contextlib.suppress(OSError):
            b.go()
        monkeypatch.setattr(os, "replace", real)
        if len(seen) <= n:
            break
        b.check(build, then)
        n += 1
    assert n > 3, seen


def test_a_break_of_another_pc_at_the_id(tmp_path, monkeypatch):
    """Another PC's push went while it replaced the card's id: the card has none, only its .part. A PC with 0.2.2's
    entries doesn't take the card for the one 0.2.2 wrote."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.start("empty")
    b.go(new_out(b.other, V2))
    b.ftp.steps, b.ftp.break_at = [], None
    third = new_out(tmp_path / "third", V2)
    real = b.ftp.rename
    monkeypatch.setattr(b.ftp, "rename", lambda *a: (_ for _ in ()).throw(EOFError()))
    with pytest.raises(EOFError):
        b.go(third)
    monkeypatch.setattr(b.ftp, "rename", real)
    assert ID[1:] not in files_of(b.card) and ID[1:] + ".part" in files_of(b.card)
    b.by_0_2_2("ftp")
    assert b.go().uploaded == 3
    assert {n: files_of(b.card)[n] for n in V1} == V1


# ---- what servers answer

@pytest.mark.parametrize("has", [FolderFTP.has, ("SIZE", "MDTM"), ()], ids=["MLSD", "SIZE", "neither"])
@pytest.mark.parametrize("codes", [(FolderFTP.codes, 550), ({}, 450), ({}, 550)], ids=["ftpd", "450", "550"])
@pytest.mark.parametrize("folder", [False, True], ids=["empty card", "folder there"])
def test_a_missing_file_by_any_code(tmp_path, monkeypatch, has, codes, folder):
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.ftp.has, (b.ftp.codes, b.ftp.other_code) = has, codes
    b.card.mkdir()
    if folder:
        (b.card / "ff7-recomp-nx").mkdir()
    new_out(b.out, V1)
    assert b.go().uploaded == 2
    ident = card_id(b.card)
    assert b.go().uploaded == (0 if has else 2)
    fill(b.out / "sd", V2)
    assert b.go().uploaded == 2
    assert files_of(b.card) == {**V2, ID[1:]: ident.encode() + b"\n"}
    b.ftp.steps = []
    shutil.rmtree(b.card)
    b.card.mkdir()
    assert b.go().uploaded == 2
    # a server that can't tell whether a file is there: each is deleted first
    assert len([s for s in b.ftp.steps if s[0] == "DELE"]) == (0 if has else 3)


@pytest.mark.parametrize("code", [450, 550])
@pytest.mark.parametrize("has", [FolderFTP.has, ("SIZE", "MDTM")], ids=["MLSD", "SIZE"])
def test_an_id_that_cannot_be_read_is_unknown(tmp_path, monkeypatch, has, code):
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.ftp.has, b.ftp.codes = has, {"RETR": code}
    b.start("another pc")
    was = card_id(b.card)
    b.ftp.unreadable = (ID,)
    assert b.go().uploaded == 3
    b.ftp.unreadable = ()
    assert card_id(b.card) != was
    assert {n: files_of(b.card)[n] for n in V1} == V1
    assert b.go().uploaded == 0


def test_a_listing_without_types(tmp_path, monkeypatch):
    """Nothing can be skipped, as before; but what is listed is there, so the rename onto it isn't refused."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.ftp.types = False
    new_out(b.out, V1)
    b.card.mkdir()
    for _ in range(2):
        assert b.go().uploaded == 2
    assert len(pushed(b.out)) == 1


@pytest.mark.parametrize("known", [True, False], ids=["known id", "unknown id"])
def test_an_id_listed_in_capitals(tmp_path, monkeypatch, known):
    """The card's file system ignores the case: CARD-ID.TXT is the id, and is read, or replaced."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.start("update" if known else "another pc")
    was = card_id(b.card)
    b.ftp.listed = staticmethod(lambda name: name.upper() if name.startswith("card-id") else name)
    assert b.go().uploaded == 3
    assert (card_id(b.card) == was) is known
    assert {n: files_of(b.card)[n] for n in V1} == (V2 if known else V1)
    assert b.go().uploaded == 0


def test_a_card_that_0_2_2_wrote_both_ways(tmp_path, monkeypatch):
    """V1 over FTP, then V2 in the reader, both with 0.2.2; now V1 over FTP again. Only a file that both ways' entries
    have alike counts as on the card."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.start("no id, two builds")
    assert b.go().uploaded == 3
    assert {n: files_of(b.card)[n] for n in V1} == V1
    b.start("no id, two builds")
    both = {**V2, "app/a.bin": V1["app/a.bin"]}
    fill(b.card, both)
    b.by_0_2_2("folder", build=both)
    rep = b.go()
    assert (rep.uploaded, rep.skipped, rep.kept) == (2, 1, 1)   # b.bin and boosters.txt
    assert {n: files_of(b.card)[n] for n in V1} == V1


def test_an_id_that_cannot_be_read_in_a_folder_is_unknown(tmp_path, monkeypatch):
    b = Breaks(tmp_path, monkeypatch, "folder")
    b.start("another pc")

    def read(*a, **k):
        raise PermissionError(13, "Permission denied")

    monkeypatch.setattr(sdcopy, "open", lambda p, mode: read() if str(p).endswith("card-id.txt") else open(p, mode),
                        raising=False)
    assert b.go().uploaded == 3
    assert {n: files_of(b.card)[n] for n in V1} == V1


def test_after_0_2_2_only_what_it_changed_is_sent(tmp_path, monkeypatch):
    """0.2.2 put another build on a card with an id, over the other way than the next push goes: the files it changed
    are sent, those both versions recorded alike are not, and its entries are used up."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    b.start("back to 0.2.2")
    same = {"app/a.bin": V1["app/a.bin"], "ff7-recomp-nx/b.bin": V2["ff7-recomp-nx/b.bin"]}
    fill(b.card, same)
    now = pushed(b.out)
    now["192.0.2.20:5000"]["/ff7-recomp-nx/b.bin"] = hashlib.sha256(V2["ff7-recomp-nx/b.bin"]).hexdigest()
    (b.out / ".pushed.json").write_text(json.dumps(now))
    rep = b.go(way="folder")
    assert (rep.uploaded, rep.skipped, rep.kept) == (2, 1, 1)   # a.bin and boosters.txt
    assert {n: files_of(b.card)[n] for n in V2} == V2
    assert list(pushed(b.out)) == ["card:" + card_id(b.card)]


@pytest.mark.parametrize("between", ["a card with an id", "a card without one", "another pc's card"])
def test_after_0_2_2_on_one_of_two_cards(tmp_path, monkeypatch, between):
    """0.2.2 wrote to the first card; the next push goes to the second. Then the first is still not taken for what it
    was before 0.2.2."""
    b = Breaks(tmp_path, monkeypatch, "ftp")
    first, second = tmp_path / "first", tmp_path / "second"

    def swap(old, new):
        b.card.rename(old)
        new.rename(b.card)

    b.start("empty")
    second.mkdir()
    fill(b.out / "sd", V2)
    b.go()
    swap(first, second)
    if between != "a card without one":
        b.go(b.out if between == "a card with an id" else new_out(b.other, V1))
    fill(first, V1)
    b.by_0_2_2("folder")
    b.go()
    swap(second, first)
    assert b.go().uploaded == 2
    assert {n: files_of(b.card)[n] for n in V2} == V2


# ---- progress, and a console that doesn't answer

def test_progress_counts_bytes_and_files_to_the_total(console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"a" * 50_000, "app/b.bin": b"b" * 20_000, "app/empty": b""},
                  {TOML: b"t" * 300, BOOSTERS: b"b" * 40})
    fill(card[1], {TOML: b"theirs"})
    cost = ftp.Conn.file_cost
    total = 50_000 + 20_000 + 300 + 40 + 5 * cost
    for uploaded, there in ((4, 300 + cost), (0, total)):   # sent and kept, then skipped and kept
        seen, were = [], []

        def progress(done, total, found=0):
            seen.append((done, total))
            were.append(found)

        assert console.push(out, on_progress=progress).uploaded == uploaded
        assert were[0] == 0 and were[-1] == there and were == sorted(were)
        assert seen[0] == (0, total) and seen[-1] == (total, total) and seen == sorted(seen)
        assert {t for _, t in seen} == {total}
        assert max(b - a for (a, _), (b, _) in zip(seen, seen[1:])) <= 50_000 + cost   # one file at a time
    assert len(seen) == 6   # what is skipped or kept counts whole


def test_progress_never_goes_back_when_a_file_fails(console, card, tmp_path):
    out = new_out(tmp_path / "out", {"app/a.bin": b"a" * 1000, "app/b.bin": b"b" * 3_000_000})
    seen = []
    with console.cut_after(100_000), pytest.raises(ftplib.all_errors):
        console.push(out, on_progress=lambda d, t: seen.append((d, t)))
    total, first = 3_001_000 + 2 * ftp.Conn.file_cost, 1000 + ftp.Conn.file_cost
    assert seen[0] == (0, total) and seen == sorted(seen) and first < seen[-1][0] <= first + 3_000_000


def test_a_console_that_does_not_answer(tmp_path, console):
    out = new_out(tmp_path / "out", {"app/a.bin": b"1"})
    with socket.socket() as s:   # a port nobody listens on, once it is closed
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    with pytest.raises(ftp.ConnectFailed) as e:
        ftp.push(str(out), "127.0.0.1", port)
    assert isinstance(e.value, ftp.FtpToolError) and isinstance(e.value.__cause__, ConnectionRefusedError)
    assert str(e.value) == e.value.__cause__.strerror
    console.fault = lambda cmd, path: "drop"
    with pytest.raises(ftp.ConnectFailed) as e:
        console.push(out)
    assert str(e.value) == "the FTP server closed the connection"
    console.fault = lambda cmd, path: "refuse"
    with pytest.raises(ftp.ConnectFailed) as e:
        console.push(out)
    assert str(e.value) == "550 refused by the test"
    # lost on the way: what it was before
    console.once("STOR", "/app/a.bin.part", "drop")
    with pytest.raises(ftplib.all_errors) as e:
        console.push(out)
    assert not isinstance(e.value, ftp.FtpToolError)


def test_parse_target_spaces():
    assert ftp.parse_target(" 192.0.2.5:5000 ") == ("192.0.2.5", 5000)
    assert ftp.parse_target("192.0.2.5 :5000") == ("192.0.2.5", 5000)   # the host keeps no trailing space
    assert ftp.parse_target("192.0.2.5 : 5000") == ("192.0.2.5", 5000)
    for bad in ("192.0 .2.5:5000", "192.0.2.5", ":5000", "192.0.2.5:", "192.0.2.5:0", "192.0.2.5:5 000"):
        with pytest.raises(ValueError):
            ftp.parse_target(bad)
