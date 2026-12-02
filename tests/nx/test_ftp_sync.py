"""tools/nx/ftp.py sync against a pyftpdlib server on localhost.

The server runs three ways: with MFMT (sync sets the remote mtime and compares it exactly), without
MFMT (the console's ftpd: mtimes are read, not set), and with neither MLSD/MLST nor MDTM (size only).
"""
import importlib.util
import logging
import os
import threading
import time

import pytest

pyftpdlib = pytest.importorskip("pyftpdlib")
from pyftpdlib.authorizers import DummyAuthorizer  # noqa: E402
from pyftpdlib.handlers import FTPHandler  # noqa: E402
from pyftpdlib.servers import FTPServer  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
_spec = importlib.util.spec_from_file_location("nx_ftp", os.path.join(ROOT, "tools", "nx", "ftp.py"))
nx_ftp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(nx_ftp)

logging.getLogger("pyftpdlib").setLevel(logging.WARNING)
# pyftpdlib's own: an anonymous user with write access (wanted here), and its use of utcfromtimestamp
pytestmark = pytest.mark.filterwarnings("ignore:write permissions assigned to anonymous user",
                                        "ignore::DeprecationWarning:pyftpdlib.handlers.ftp.control")

MODES = {
    "mfmt": (),
    "no-mfmt": ("MFMT",),
    "size-only": ("MFMT", "MLSD", "MLST", "MDTM"),
}


@pytest.fixture(params=sorted(MODES))
def server(request, tmp_path):
    root = tmp_path / "remote"
    root.mkdir()
    auth = DummyAuthorizer()
    auth.add_anonymous(str(root), perm="elradfmwMT")
    drop = MODES[request.param]
    handler = type("Handler", (FTPHandler,), {
        "authorizer": auth,
        "proto_cmds": {k: v for k, v in FTPHandler.proto_cmds.items() if k not in drop},
    })
    srv = FTPServer(("127.0.0.1", 0), handler)
    stop = threading.Event()

    def run():  # the server is closed on its own thread, once its loop has stopped
        while not stop.is_set():
            srv.serve_forever(timeout=0.05, blocking=False, handle_exit=False)
        srv.close_all()

    t = threading.Thread(target=run, daemon=True)
    t.start()
    yield {"port": srv.address[1], "root": root, "mode": request.param}
    stop.set()
    t.join(5)


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def sync(server, local):
    with nx_ftp.connect("127.0.0.1", server["port"]) as conn:
        return nx_ftp.sync(conn, str(local), "/sd/app")


def test_sync_uploads_new_skips_unchanged_reuploads_changed(server, tmp_path):
    local = tmp_path / "local"
    write(local / "a.nro", b"A" * 1000)
    write(local / "sub" / "b.txt", b"hello")
    # mtimes a few minutes in the past, so "remote copy no older than local" holds on the no-MFMT
    # server even within the same second
    for p in (local / "a.nro", local / "sub" / "b.txt"):
        st = p.stat()
        os.utime(p, (st.st_atime - 300, st.st_mtime - 300))

    assert sync(server, local) == 2
    assert (server["root"] / "sd" / "app" / "a.nro").read_bytes() == b"A" * 1000
    assert (server["root"] / "sd" / "app" / "sub" / "b.txt").read_bytes() == b"hello"

    assert sync(server, local) == 0

    # "touch" b.txt: new content of the same size, written a second after the last upload (the
    # no-MFMT server's mtimes are upload times, at one-second resolution)
    time.sleep(1.1)
    p = local / "sub" / "b.txt"
    p.write_bytes(b"HELLO")
    os.utime(p, None)
    if server["mode"] == "size-only":
        # size-only can't see a same-size change; a size change it does see
        p.write_bytes(b"HELLO!")
    assert sync(server, local) == 1
    assert (server["root"] / "sd" / "app" / "sub" / "b.txt").read_bytes() in (b"HELLO", b"HELLO!")

    assert sync(server, local) == 0


def test_put_get_ls_and_failure_exit(server, tmp_path, capsys):
    src = tmp_path / "x.bin"
    src.write_bytes(bytes(range(256)) * 4)
    args = ["--host", "127.0.0.1", "--port", str(server["port"])]
    assert nx_ftp.main(args + ["put", str(src), "/switch/ff7-recomp-nx/x.bin"]) == 0
    assert nx_ftp.main(args + ["ls", "/switch/ff7-recomp-nx"]) == 0
    assert "x.bin" in capsys.readouterr().out
    dst = tmp_path / "back" / "x.bin"
    assert nx_ftp.main(args + ["get", "/switch/ff7-recomp-nx/x.bin", str(dst)]) == 0
    assert dst.read_bytes() == src.read_bytes()
    assert nx_ftp.main(args + ["get", "/nope/missing.txt", str(tmp_path / "m.txt")]) != 0
