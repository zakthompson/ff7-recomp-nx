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

# mode: (commands the server lacks, whether its MLSD entries carry "modify")
MODES = {
    "mfmt": ((), True),
    "no-mfmt": (("MFMT",), True),
    "size-only": (("MFMT", "MLSD", "MLST", "MDTM"), True),
    "no-modify": (("MFMT",), False),  # MLST and MDTM, but MLSD entries without modify
}
# the notes sync gives about how it compares, per mode: each exactly once per connection
NOTES = {
    "mfmt": (),
    "no-mfmt": ("can't set mtimes",),
    "size-only": ("compares sizes only",),
    "no-modify": ("can't set mtimes", "gave no mtime for some files"),
}


@pytest.fixture(params=sorted(MODES))
def server(request, tmp_path):
    root = tmp_path / "remote"
    root.mkdir()
    auth = DummyAuthorizer()
    auth.add_anonymous(str(root), perm="elradfmwMT")
    drop, modify = MODES[request.param]

    def init(self, *a, **kw):
        FTPHandler.__init__(self, *a, **kw)
        if not modify:
            self._current_facts = ["type", "perm", "size"]

    handler = type("Handler", (FTPHandler,), {
        "authorizer": auth,
        "proto_cmds": {k: v for k, v in FTPHandler.proto_cmds.items() if k not in drop},
        "__init__": init,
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
        return nx_ftp.sync(conn, str(local), "/sd/app").uploaded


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
    if server["mode"] in ("size-only", "no-modify"):
        # size-only can't see a same-size change; a size change it does see
        p.write_bytes(b"HELLO!")
    assert sync(server, local) == 1
    assert (server["root"] / "sd" / "app" / "sub" / "b.txt").read_bytes() in (b"HELLO", b"HELLO!")

    assert sync(server, local) == 0


def test_comparison_note_said_once(server, tmp_path, capsys):
    local = tmp_path / "local"
    for rel in ("a.bin", "b.bin", "sub/c.bin", "sub/deeper/d.bin"):
        write(local / rel, rel.encode() * 10)
        st = (local / rel).stat()
        os.utime(local / rel, (st.st_atime - 300, st.st_mtime - 300))
    with nx_ftp.connect("127.0.0.1", server["port"]) as conn:
        assert nx_ftp.sync(conn, str(local), "/sd/app").uploaded == 4
        assert nx_ftp.sync(conn, str(local), "/sd/app").uploaded == 0  # the same connection: no second note
    err = capsys.readouterr().err
    notes = NOTES[server["mode"]]
    assert err.count("ftp.py: ") == len(notes), err
    for note in notes:
        assert err.count(note) == 1, err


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


# ---- seed-only sync, push (sd/ then sd-seed/), mv

def conn_to(server):
    return nx_ftp.connect("127.0.0.1", server["port"])


def test_seed_only_keeps_remote(server, tmp_path, capsys):
    local = tmp_path / "seed"
    write(local / "game" / "FFNx.toml", b"template")
    write(local / "boosters.txt", b"speed=1\n")
    write(server["root"] / "game" / "FFNx.toml", b"edited")
    with conn_to(server) as conn:
        rep = nx_ftp.sync(conn, str(local), "/", seed_only=True)
    assert (server["root"] / "game" / "FFNx.toml").read_bytes() == b"edited"
    assert (server["root"] / "boosters.txt").read_bytes() == b"speed=1\n"
    assert (rep.uploaded, rep.kept) == (1, 1)
    assert "kept /game/FFNx.toml (seed-only: already on the card)" in capsys.readouterr().out


def make_out(tmp_path):
    out = tmp_path / "out"
    write(out / "sd" / "app" / "a.bin", b"owned")
    write(out / "sd-seed" / "game" / "FFNx.toml", b"template")
    write(out / "sd-seed" / "boosters.txt", b"speed=1\n")
    return out


def test_push_reseed_overwrites(server, tmp_path, capsys):
    out = make_out(tmp_path)
    write(server["root"] / "game" / "FFNx.toml", b"edited")
    nx_ftp.push(str(out), "127.0.0.1", server["port"])
    assert (server["root"] / "game" / "FFNx.toml").read_bytes() == b"edited"
    assert (server["root"] / "app" / "a.bin").read_bytes() == b"owned"
    assert "--reseed" not in capsys.readouterr().out
    nx_ftp.push(str(out), "127.0.0.1", server["port"], reseed=True)
    assert (server["root"] / "game" / "FFNx.toml").read_bytes() == b"template"
    assert "push: --reseed: the card's seed files are overwritten" in capsys.readouterr().out


def test_push_returns_summed_report(server, tmp_path):
    out = make_out(tmp_path)
    write(server["root"] / "game" / "FFNx.toml", b"edited")
    for p in (out / "sd" / "app" / "a.bin",):
        st = p.stat()
        os.utime(p, (st.st_atime - 300, st.st_mtime - 300))
    first = nx_ftp.push(str(out), "127.0.0.1", server["port"])
    assert (first.uploaded, first.kept) == (2, 1)   # a.bin and boosters.txt; FFNx.toml kept
    second = nx_ftp.push(str(out), "127.0.0.1", server["port"])
    assert (second.uploaded, second.kept) == (0, 2)
    assert second.skipped == 1


def test_mv_renames(server, tmp_path, capsys):
    write(server["root"] / "x" / "a.bin", b"data")
    args = ["--host", "127.0.0.1", "--port", str(server["port"])]
    assert nx_ftp.main(args + ["mv", "/x/a.bin", "/y/b.bin"]) == 0
    assert (server["root"] / "y" / "b.bin").read_bytes() == b"data"
    assert not (server["root"] / "x" / "a.bin").exists()
    with conn_to(server) as conn:
        nx_ftp.mv(conn, "/y/b.bin", "/y/c.bin")
    assert (server["root"] / "y" / "c.bin").exists()
    assert nx_ftp.main(args + ["mv", "/nope", "/z"]) != 0
