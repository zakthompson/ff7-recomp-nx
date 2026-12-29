"""The window's update check (ff7nx/updates.py): which answers make a banner, what one log line says about the others,
and what goes out. No test reaches the network: fetch is replaced, or is pointed at a server on 127.0.0.1."""
import http.server
import io
import json
import ssl
import sys
import threading
import types
import urllib.error
import urllib.request

import pytest

from ff7nx import updates

RELEASES = "https://github.com/zakthompson/ff7-recomp-nx/releases/"


def answer(tag="nx-v0.3.1", **more):
    body = {"tag_name": tag, "draft": False, "prerelease": False, "html_url": f"{RELEASES}tag/{tag}"}
    body.update(more)
    return json.dumps(body).encode()


def run(current, body):
    """check() over a fetch that returns body, or raises it; (result, log lines, fetch's calls)."""
    lines, calls = [], []

    def fetch(url, headers, timeout):
        calls.append((url, headers, timeout))
        if isinstance(body, BaseException):
            raise body
        return body

    return updates.check(current, fetch=fetch, log=lines.append), lines, calls


@pytest.mark.parametrize("current, tag", [("0.3.0", "0.3.1"), ("0.9.0", "0.10.0"), ("0.9.9", "1.0.0"),
                                          ("0.3.0-rc1", "0.3.0"), ("0.3.0-rc2", "0.3.1")])
def test_a_newer_release(current, tag):
    got, lines, _ = run(current, answer("nx-v" + tag))
    assert got == updates.Release(tag, f"{RELEASES}tag/nx-v{tag}")
    assert lines == []


@pytest.mark.parametrize("current, tag", [("0.3.0", "0.3.0"), ("0.3.1", "0.3.0"), ("0.10.0", "0.9.0"),
                                          ("0.3.1-rc1", "0.3.0")])
def test_nothing_newer(current, tag):
    got, lines, _ = run(current, answer("nx-v" + tag))
    assert got is None
    assert lines == [f"update check: no newer version (the latest release is {tag}, this is {current})"]


def test_candidates_compare_by_their_number():
    order = ["0.2.9", "0.3.0-rc2", "0.3.0-rc10", "0.3.0"]
    assert sorted(order, key=updates._version) == order


@pytest.mark.parametrize("current", ["dev", "0.1.0-3-gabc1234", "0.3.0-dirty", "0.0.0-gabc1234", "abc1234",
                                     "0.3.0-rc1-2-gabc1234", "0.3", ""])
def test_a_development_build_does_not_ask(current):
    assert run(current, answer("nx-v9.0.0")) == (None, [], [])


@pytest.mark.parametrize("body, says", [
    (answer(draft=True), "draft or a pre-release"),
    (answer(prerelease=True), "draft or a pre-release"),
    (b"{not json", "could not be read"),
    (b"\xff\xfe\x00", "could not be read"),
    (b"[]", "could not be read"),
    (b"[" * 100000, "could not be read"),
    (json.dumps({"html_url": RELEASES}).encode(), "is not a version"),
    (answer(None), "is not a version"),
    (answer(7), "is not a version"),
    (answer("v0.3.1"), "is not a version"),
    (answer("nx-v0.3.1-rc1"), "is not a version"),
    (answer("nx-v0.3"), "is not a version"),
    (answer("nx-v0.3.1\n"), "is not a version"),
    (answer("nx-v" + "9" * 5000 + ".0.0"), "could not be read"),
    (urllib.error.HTTPError("u", 403, "rate limit\r\nexceeded", {}, None), "GitHub answered HTTP 403"),
    (TimeoutError("timed out"), "GitHub could not be reached (timed out)"),
    (urllib.error.URLError(ssl.SSLCertVerificationError("certificate verify failed")), "certificate verify failed"),
    (OSError("two\nlines\u2028and\x1b[31m more"), "GitHub could not be reached (two lines and [31m more)"),
    (ValueError("x" * 5000), "GitHub could not be reached"),
])
def test_a_failure_is_one_line_and_no_banner(body, says):
    got, lines, _ = run("0.3.0", body)
    assert got is None
    (line,) = lines
    assert line.startswith("update check: ") and says in line
    assert line.isascii() and line.isprintable() and len(line) < 300


@pytest.mark.parametrize("url", [
    None, 5, "", "http://github.com/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://github.com.example.org/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://github.com@example.org/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://user@github.com/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://github.com:8443/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://github.com/someone/ff7-recomp-nx/releases/tag/x",
    "https://github.com/zakthompson/ff7-recomp-nx/releases",
    "https://github.com/zakthompson/ff7-recomp-nx/releases/../../../someone/x",
    "https://github.com/zakthompson/ff7-recomp-nx/releases/%2e%2E/x",
    "https://github.com/zakthompson/ff7-recomp-nx/releases/..%2F..%2Fx",
    "https://github.com/zakthompson/ff7-recomp-nx/releases/..\\..\\x",
    "https://github.com/zakthompson/ff7-recomp-nx/releases/.\t./x",
    " https://github.com/zakthompson/ff7-recomp-nx/releases/tag/x",
    "https://[github.com/zakthompson/ff7-recomp-nx/releases/tag/x",
])
def test_only_this_projects_release_pages_are_offered(url):
    got, lines, _ = run("0.3.0", answer(html_url=url))
    assert got is None and len(lines) == 1 and lines[0].isprintable()


def test_the_request():
    _, _, calls = run("0.3.0", answer())
    assert calls == [("https://api.github.com/repos/zakthompson/ff7-recomp-nx/releases/latest",
                      {"User-Agent": "ff7-recomp-nx", "Accept": "application/vnd.github+json"}, 10)]


def test_a_log_that_fails_does_not_get_out():
    def log(line):
        raise OSError("disk full")

    assert updates.check("0.3.0", fetch=lambda *a: b"nonsense", log=log) is None


def test_the_line_survives_a_console_that_is_not_utf_8():
    console = io.TextIOWrapper(io.BytesIO(), encoding="cp1252")

    def fetch(*a):
        raise OSError("接続できません")

    assert updates.check("0.3.0", fetch=fetch, log=lambda line: print(line, file=console, flush=True)) is None
    assert b"update check: GitHub could not be reached (\\u63a5" in console.buffer.getvalue()


def test_the_default_fetch_is_the_modules_own(monkeypatch):
    monkeypatch.setattr(updates, "fetch", lambda *a: answer())
    assert updates.check("0.3.0").version == "0.3.1"


# --- the certificates --------------------------------------------------------------------------------------------

def loaded_files(monkeypatch):
    files = []
    real = ssl.SSLContext.load_verify_locations

    def load(self, cafile=None, capath=None, cadata=None):
        if cafile:
            files.append(cafile)
        else:
            real(self, capath=capath, cadata=cadata)   # Windows: the system store's certificates

    monkeypatch.setattr(ssl.SSLContext, "load_verify_locations", load)
    return files


@pytest.mark.parametrize("certifi", [None, types.SimpleNamespace(where=lambda: "stand-in.pem")])
def test_the_certificates(monkeypatch, certifi):
    monkeypatch.setitem(sys.modules, "certifi", certifi)   # None: importing it raises ImportError
    files = loaded_files(monkeypatch)
    ctx = updates.https_context()
    assert files == (["stand-in.pem"] if certifi else [])
    assert ctx.verify_mode == ssl.CERT_REQUIRED and ctx.check_hostname


def test_certificates_that_cannot_be_loaded_are_a_log_line(monkeypatch, server):
    monkeypatch.setitem(sys.modules, "certifi", types.SimpleNamespace(where=lambda: "/nonexistent/ca.pem"))
    monkeypatch.setattr(updates, "LATEST", server.url)
    lines = []
    assert updates.check("0.3.0", log=lines.append) is None
    assert len(lines) == 1 and server.requests == []


# --- the default fetch, against a server on this computer --------------------------------------------------------

@pytest.fixture
def server(monkeypatch):
    """A server on 127.0.0.1. .reply(handler) answers a GET; .requests holds (path, headers) of each."""
    monkeypatch.setenv("no_proxy", "*")   # this computer's proxy settings must not take 127.0.0.1 away
    s = types.SimpleNamespace(requests=[], release=threading.Event())

    def plain(h, body=b"{}", status=200, headers=()):
        h.send_response(status)
        for name, value in headers:
            h.send_header(name, value)
        h.send_header("Content-Length", str(len(body)))
        h.end_headers()
        h.wfile.write(body)

    s.plain, s.reply = plain, plain

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            s.requests.append((self.path, [(k.lower(), v) for k, v in self.headers.items()]))
            try:
                s.reply(self)
            except OSError:
                pass   # the client gave up

        def log_message(self, *args):
            pass

    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=httpd.serve_forever, args=(0.05,), daemon=True).start()
    s.url = f"http://127.0.0.1:{httpd.server_address[1]}/latest"
    yield s
    s.release.set()
    httpd.shutdown()
    httpd.server_close()


def get(server, timeout=5, **kw):
    return updates.fetch(server.url, dict(updates.HEADERS), timeout, **kw)


def test_what_goes_out(server):
    assert get(server) == b"{}"
    ((_, headers),) = server.requests
    assert sorted(k for k, _ in headers) == ["accept", "accept-encoding", "connection", "host", "user-agent"]
    assert dict(headers)["user-agent"] == "ff7-recomp-nx"
    assert dict(headers)["accept"] == "application/vnd.github+json"
    assert dict(headers)["accept-encoding"] == "identity"


def test_a_403(server):
    server.reply = lambda h: server.plain(h, status=403)
    with pytest.raises(urllib.error.HTTPError) as e:
        get(server)
    assert e.value.code == 403


def test_the_size_limit(server):
    server.reply = lambda h: server.plain(h, b" " * updates.LIMIT)
    assert len(get(server)) == updates.LIMIT
    server.reply = lambda h: server.plain(h, b" " * (updates.LIMIT + 1))
    with pytest.raises(OSError, match="over 1 MB"):
        get(server)


def stall(server, sent):
    def reply(h):
        h.send_response(200)
        h.send_header("Content-Length", "100")
        h.end_headers()
        h.wfile.write(sent)
        server.release.wait(30)
    return reply


def test_an_answer_that_stalls(server):
    server.reply = stall(server, b"")
    with pytest.raises(TimeoutError):
        get(server, timeout=0.2)


def test_an_answer_that_trickles_past_15_seconds(server):
    """Each piece arrives within the socket's timeout; the clock says that all of them together took too long."""
    server.reply = stall(server, b"{")
    times = iter([100.0, 100.0, 115.1])
    with pytest.raises(OSError, match="too long"):
        get(server, clock=lambda: next(times))


REFUSED = "sent the check to another address"


def test_a_redirect_elsewhere_is_not_followed(server):
    server.reply = lambda h: server.plain(h, status=302, headers=[("Location", "/other")])
    with pytest.raises(OSError, match=REFUSED):
        get(server)
    assert len(server.requests) == 1


# asked of the handler itself: no request can leave this computer, however broken its check is
@pytest.mark.parametrize("to", ["http://github.com/x", "https://example.org/x", "https://github.com.example.org/x",
                                "https://github.com:444/x", "https://someone@github.com/x", "ftp://github.com/x"])
def test_a_redirect_to_an_outside_address_is_refused(to):
    request = urllib.request.Request("https://api.github.com/a", headers=updates.HEADERS)
    with pytest.raises(OSError, match=REFUSED):
        updates._GitHubOnly().redirect_request(request, io.BytesIO(), 302, "Found", {}, to)


def test_the_body_of_a_followed_redirect_is_not_read(server, monkeypatch):
    """urllib would read it whole, outside the size and time limits. Here it never ends: reading it times out."""
    monkeypatch.setattr(updates._GitHubOnly, "allows", lambda self, url: True)   # this server stands for GitHub

    def reply(h):
        if h.path == "/next":
            return server.plain(h)
        h.send_response(302)
        h.send_header("Location", "/next")
        h.send_header("Content-Length", str(50 * updates.LIMIT))
        h.end_headers()
        h.wfile.write(b"x" * 1000)
        server.release.wait(30)

    server.reply = reply
    assert get(server, timeout=1) == b"{}"
    assert [path for path, _ in server.requests] == ["/latest", "/next"]


@pytest.mark.parametrize("to", ["https://github.com/x", "https://api.github.com/repositories/1/releases/latest"])
def test_a_redirect_within_github_is_followed_with_the_same_headers(to):
    request = urllib.request.Request("https://api.github.com/a", headers=updates.HEADERS)
    new = updates._GitHubOnly().redirect_request(request, io.BytesIO(), 301, "Moved", {}, to)
    assert new.full_url == to and new.header_items() == request.header_items()
