"""The window's update check: is there a newer release than this one? Once at each start it asks GitHub's public API for
the repository's latest release, and nothing else: it downloads no release, and the request says nothing about the player
or their PC beyond the project's name. Whatever goes wrong, the window shows nothing and the log gets one line that says
why. Plain Python with no Qt.
"""
import json
import re
import ssl
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass

LATEST = "https://api.github.com/repos/zakthompson/ff7-recomp-nx/releases/latest"
RELEASES = "/zakthompson/ff7-recomp-nx/releases/"   # on github.com: the only pages the banner may open
HEADERS = {"User-Agent": "ff7-recomp-nx", "Accept": "application/vnd.github+json"}
TIMEOUT = 10        # seconds for the socket: connecting, and each wait for more of the answer
TOTAL = 15          # and for the whole answer, since one that trickles in never meets the socket's timeout
LIMIT = 1 << 20     # bytes of answer
# a release (0.3.0) or a candidate (0.3.0-rc1), as the release workflow writes them into version.py
VERSION = re.compile(r"([0-9]+)\.([0-9]+)\.([0-9]+)(?:-rc([0-9]+))?")


@dataclass(frozen=True)
class Release:
    version: str   # without nx-v
    url: str       # its page


class _Refused(OSError):
    """An answer that fetch() won't take; the message is the log's wording."""


class _GitHubOnly(urllib.request.HTTPRedirectHandler):
    def allows(self, url):
        to = urllib.parse.urlsplit(url)
        return to.scheme == "https" and to.netloc in ("github.com", "api.github.com")

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        # urllib would read the whole body of a redirect it follows, outside the size and time limits; closed, it reads
        # as empty
        fp.close()
        if not self.allows(newurl):
            raise _Refused("GitHub's answer sent the check to another address")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def https_context() -> ssl.SSLContext:
    """Verifies against the system's certificates and, where certifi is installed (the packaged app), certifi's too:
    a packaged Python may find none of the system's."""
    context = ssl.create_default_context()
    try:
        import certifi
    except ImportError:
        return context
    context.load_verify_locations(certifi.where())
    return context


def fetch(url: str, headers: dict, timeout: float, clock=time.monotonic) -> bytes:
    """The answer's body; raises on any failure."""
    deadline = clock() + TOTAL
    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=https_context()), _GitHubOnly())
    opener.addheaders = []   # urllib's own User-Agent names Python and its version
    body = bytearray()
    try:
        with opener.open(urllib.request.Request(url, headers=headers), timeout=timeout) as response:
            while True:
                if clock() > deadline:
                    raise _Refused("GitHub's answer took too long")
                piece = response.read1(1 << 16)   # what has arrived: read() would wait until it had it all
                if not piece:
                    return bytes(body)
                body += piece
                if len(body) > LIMIT:
                    raise _Refused("GitHub's answer was over 1 MB")
    except urllib.error.HTTPError as e:
        e.close()   # it holds the connection
        raise


def check(current: str, fetch=None, log=print) -> Release | None:
    """The latest release if it is newer than current (ff7nx.version.BUILDER_VERSION), else None. Never raises. A
    development build (any version that is neither a release nor a candidate) asks nothing and logs nothing.

    Blocks while it asks, so call it on a thread of its own that nothing waits for. TOTAL covers reading the body only:
    connecting, the headers and redirects are limited by TIMEOUT for each wait, not in all, and can take longer on a bad
    line. The name lookup has no limit here: it takes as long as the system's resolver does."""
    mine = _version(current)
    if mine is None:
        return None
    try:
        body = (fetch or globals()["fetch"])(LATEST, dict(HEADERS), TIMEOUT)
    except _Refused as e:
        why = str(e)
    except urllib.error.HTTPError as e:
        why = f"GitHub answered HTTP {e.code}"
    except Exception as e:
        why = f"GitHub could not be reached ({getattr(e, 'reason', e)})"
    else:
        try:
            release, why = _newer(json.loads(body), current, mine)
        except Exception as e:
            release, why = None, f"GitHub's answer could not be read ({e})"
        if release:
            return release
    # one short line, whatever the reason quotes, in ASCII: a console that can't print a character would lose the line
    line = " ".join("".join(c if c.isprintable() else " " for c in why).split())
    line = line.encode("ascii", "backslashreplace").decode()[:200]
    try:
        log(f"update check: {line}")
    except Exception:
        pass   # a log that can't be written is no reason to disturb the window
    return None


def _version(text):
    """What sorts versions (a release after its candidates), or None for anything else."""
    m = VERSION.fullmatch(text)
    if not m:
        return None
    major, minor, patch, rc = m.groups()
    return int(major), int(minor), int(patch), rc is None, int(rc or 0)


def _newer(data, current, mine):
    """(Release, "") for an answer that offers a newer one, else (None, why not)."""
    if data.get("draft") or data.get("prerelease"):
        return None, "the latest release is a draft or a pre-release"
    tag, url = data.get("tag_name"), data.get("html_url")
    theirs = tag[len("nx-v"):] if isinstance(tag, str) and tag.startswith("nx-v") else ""
    key = _version(theirs)
    if key is None or "-" in theirs:
        return None, f"the latest release's tag {str(tag)[:40]!r} is not a version"
    if not _release_page(url):
        return None, "the latest release's address is not one of this project's release pages"
    if key <= mine:
        return None, f"no newer version (the latest release is {theirs}, this is {current})"
    return Release(theirs, url), ""


def _release_page(url):
    """Whether a browser given url ends up under the project's releases on github.com. Refuses what a browser reads
    differently from urlsplit: spaces and control characters, backslashes, and ".." written with %2e or %2f."""
    if not isinstance(url, str) or not re.fullmatch(r"[!-\[\]-~]+", url):
        return False
    parts = urllib.parse.urlsplit(url)
    path = urllib.parse.unquote(parts.path)
    return (parts.scheme == "https" and parts.netloc == "github.com" and path.startswith(RELEASES)
            and ".." not in path.split("/") and "\\" not in path)
