"""builder/ff7nx/ftp.py push(): files are skipped by content (.pushed.json), not by size and date."""
import json
import logging
import os
import threading

import pytest

pytest.importorskip("pyftpdlib")
from pyftpdlib.authorizers import DummyAuthorizer  # noqa: E402
from pyftpdlib.handlers import FTPHandler  # noqa: E402
from pyftpdlib.servers import FTPServer  # noqa: E402

from ff7nx import ftp  # noqa: E402

logging.getLogger("pyftpdlib").setLevel(logging.WARNING)
pytestmark = pytest.mark.filterwarnings("ignore:write permissions assigned to anonymous user",
                                        "ignore::DeprecationWarning:pyftpdlib.handlers.ftp.control")


@pytest.fixture
def card(tmp_path):
    root = tmp_path / "card"
    root.mkdir()
    auth = DummyAuthorizer()
    auth.add_anonymous(str(root), perm="elradfmwMT")
    # no MFMT: the console's ftpd, whose remote mtime is the upload time
    cmds = {k: v for k, v in FTPHandler.proto_cmds.items() if k != "MFMT"}
    srv = FTPServer(("127.0.0.1", 0), type("H", (FTPHandler,), {"authorizer": auth, "proto_cmds": cmds}))
    stop = threading.Event()

    def run():
        while not stop.is_set():
            srv.serve_forever(timeout=0.05, blocking=False, handle_exit=False)
        srv.close_all()

    t = threading.Thread(target=run, daemon=True)
    t.start()
    yield srv.address[1], root
    stop.set()
    t.join(5)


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
    assert list(data) == [f"127.0.0.1:{port}"] and list(data[f"127.0.0.1:{port}"]) == ["/app/a.bin"]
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

    def put(self, local, remote, mtime=None):
        if remote.endswith("b.bin"):
            raise ftp.FtpToolError("connection lost")
        return real(self, local, remote, mtime)

    monkeypatch.setattr(ftp.Conn, "put", put)
    with pytest.raises(ftp.FtpToolError):
        ftp.push(str(out), "127.0.0.1", port)
    data = json.loads((out / ".pushed.json").read_text())
    assert list(data[f"127.0.0.1:{port}"]) == ["/app/a.bin"]
    assert not (out / ".pushed.json.tmp").exists()


def test_sha256_streams_large_file(tmp_path):
    p = tmp_path / "big"
    p.write_bytes(b"x" * (3 << 20) + b"y")
    import hashlib
    assert ftp.sha256_file(str(p)) == hashlib.sha256(p.read_bytes()).hexdigest()
