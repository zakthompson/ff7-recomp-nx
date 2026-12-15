"""The developer's console address for tools/nx/ftp.py and tools/nx/stage_sd.py push.

The tracked tree names no console: the address is --host/--port, else FF7NX_CONSOLE ("HOST:PORT", or HOST alone for
the default port) from the environment, else the FF7NX_CONSOLE line of tools/env.local.sh (gitignored; the template
is tools/env.local.sh.example), read here too so a script run without `. tools/env.sh` finds it. The builder
(builder/ff7nx) takes the player's --ftp HOST:PORT and never reads this.
"""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LOCAL = os.path.join(ROOT, "tools", "env.local.sh")
VAR = "FF7NX_CONSOLE"
_LINE = re.compile(r"""^\s*(?:export\s+)?FF7NX_CONSOLE=(["']?)([^"'\s#]*)\1\s*(?:#.*)?$""")


def from_local(path=None):
    """FF7NX_CONSOLE's value in tools/env.local.sh (its last assignment), or None."""
    try:
        with open(path or LOCAL, encoding="utf-8") as f:
            vals = [m.group(2) for m in map(_LINE.match, f) if m and m.group(2)]
    except OSError:
        return None
    return vals[-1] if vals else None


def target(environ=None, local=None):
    """(host, port or None) from FF7NX_CONSOLE (the environment's, else tools/env.local.sh's), or (None, None)."""
    environ = os.environ if environ is None else environ
    s = (environ.get(VAR) or "").strip() or from_local(local)
    if not s:
        return None, None
    host, sep, port = s.rpartition(":")
    if sep and port.isdigit() and host:
        return host, int(port)
    return s, None


def resolve(ap, a, default_port, environ=None, local=None):
    """Fill a.host and a.port (both None when not given on the command line) from FF7NX_CONSOLE; argparse's error,
    with what to do, when there is no host at all."""
    host, port = target(environ, local)
    if a.host is None:
        a.host = host
    if a.port is None:
        a.port = port if (port is not None and a.host == host) else default_port
    if not a.host:
        ap.error(f"no console address: give --host (and --port), or set {VAR}=HOST:PORT in the environment or in "
                 "tools/env.local.sh (copy tools/env.local.sh.example)")
    return a
