#!/usr/bin/env python3
"""Fetch the minimum of the official LLVM release the builder bundles (spec 6.3): clang, ld.lld, clang's built-in
headers and the licence. The release, its assets' URLs, sha256 and top folders, and the files taken from each are
tools/release/llvm.json's.

usage: fetch_llvm.py [--os {macos-arm64,windows-x64,linux-x64}] [--dest DIR] [--archive FILE]

  --os       the asset (default: this machine's)
  --dest     where the LLVM goes (default $FF7_NX_STORE/llvm/<version>; tools/env.sh sets FF7_NX_STORE). The builder
             takes it as --llvm DIR, $FF7NX_LLVM, or the package's llvm/
  --archive  an already downloaded release archive to use instead of downloading it (checked the same way; kept)

The archive is downloaded beside --dest (<dest>.download, removed after), its sha256 checked against llvm.json before
anything is unpacked, then read once, as a stream, for the files llvm.json names (bin/clang and the clang-<major> it
links to, bin/ld.lld and the lld it links to; on Windows lld.exe, written as ld.lld.exe) and everything under
lib/clang/<major>/include. LICENSE.TXT (the release has none in its archives) comes from the tag's source tree, sha256
checked too. The result is assembled in <dest>.tmp and renamed into place; <dest>/.fetched names the asset, so a
second run with the same asset does nothing. Only a folder holding .fetched is ever replaced: a non-empty --dest
without it is refused and left alone.
Exit codes: 0 fetched (or already there); 1 a download, check or unpack failed (one line; nothing left at --dest);
64 usage.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import sys
import tarfile
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MANIFEST = os.path.join(ROOT, "tools", "release", "llvm.json")
OSES = ("macos-arm64", "windows-x64", "linux-x64")
STAMP = ".fetched"
CHUNK = 1 << 20
USER_AGENT = "ff7nx-fetch-llvm"


class FetchError(Exception):
    """The LLVM could not be fetched as llvm.json says; the message says why."""


def log(msg):
    print(f"fetch_llvm: {msg}", flush=True)


def host_os():
    m = platform.machine().lower()
    if sys.platform == "darwin" and m in ("arm64", "aarch64"):
        return "macos-arm64"
    if sys.platform == "win32" and m in ("amd64", "x86_64"):
        return "windows-x64"
    if sys.platform.startswith("linux") and m in ("x86_64", "amd64"):
        return "linux-x64"
    return None


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(CHUNK), b""):
            h.update(b)
    return h.hexdigest()


def download(url, path, want_sha):
    """url to path (written as path.part, renamed when whole), its sha256 checked."""
    part = path + ".part"
    h, got, t0, step = hashlib.sha256(), 0, time.time(), 256 * CHUNK
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": USER_AGENT}),
                                    timeout=60) as r, open(part, "wb") as f:
            total = int(r.headers.get("Content-Length") or 0)
            while True:
                b = r.read(CHUNK)
                if not b:
                    break
                f.write(b)
                h.update(b)
                got += len(b)
                if got // step != (got - len(b)) // step:
                    log(f"  {got >> 20} MB" + (f" of {total >> 20} MB" if total else ""))
    except OSError as e:   # URLError, HTTPError, timeouts and disk errors
        if os.path.lexists(part):
            os.unlink(part)
        raise FetchError(f"{url} could not be downloaded: {e}") from None
    if h.hexdigest() != want_sha:
        os.unlink(part)
        raise FetchError(f"{url}: sha256 {h.hexdigest()}, not llvm.json's {want_sha}")
    os.replace(part, path)
    log(f"downloaded {url} ({got >> 20} MB in {time.time() - t0:.0f}s), sha256 checked")


def _rel(name, top):
    """The member's path under the archive's top folder, or None (the top folder itself, or outside it). FetchError
    for a path under it that is not plain (an empty, . or .. part, a backslash or a ':', which Windows reads as a
    drive or a stream)."""
    if not name.startswith(top + "/"):
        return None
    rel = name[len(top) + 1:].rstrip("/")
    if not rel:
        return None
    if any(p in ("", ".", "..") or ":" in p for p in rel.split("/")) or "\\" in rel:
        raise FetchError(f"the archive holds {name!r}, which is not a plain path under {top}/")
    return rel


def unpack(archive, asset, headers, dest):
    """llvm.json's files and the headers folder from archive into dest; FetchError if one is missing."""
    files, top = asset["files"], asset["top"]
    found, links, n_headers = set(), [], 0
    try:
        with tarfile.open(archive, "r|xz") as tf:
            for m in tf:
                rel = _rel(m.name, top)
                if rel is None:
                    continue
                if rel in files:
                    out = os.path.join(dest, *files[rel].split("/"))
                    os.makedirs(os.path.dirname(out), exist_ok=True)
                    if m.issym():
                        if "/" in m.linkname or m.linkname in ("", ".", ".."):
                            raise FetchError(f"{m.name} links to {m.linkname}, outside its folder")
                        links.append((rel, m.linkname, out))
                    elif m.isfile():
                        with tf.extractfile(m) as src, open(out, "wb") as w:
                            shutil.copyfileobj(src, w, CHUNK)
                        os.chmod(out, 0o755)
                    else:
                        raise FetchError(f"{m.name} is neither a file nor a symlink")
                    found.add(rel)
                elif rel == headers or rel.startswith(headers + "/"):
                    out = os.path.join(dest, *rel.split("/"))
                    if m.isdir():
                        os.makedirs(out, exist_ok=True)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(out), exist_ok=True)
                        with tf.extractfile(m) as src, open(out, "wb") as w:
                            shutil.copyfileobj(src, w, CHUNK)
                        os.chmod(out, 0o644)
                        n_headers += 1
                    else:
                        raise FetchError(f"{m.name}: a header that is not a plain file")
    except (tarfile.TarError, EOFError, OSError) as e:
        raise FetchError(f"{archive} could not be unpacked: {e}") from None
    missing = sorted(set(files) - found)
    if missing:
        raise FetchError(f"{archive} lacks {', '.join(top + '/' + m for m in missing)}")
    if not n_headers:
        raise FetchError(f"{archive} has no {top}/{headers}/")
    for rel, target, out in links:
        sibling = os.path.dirname(rel) + "/" + target
        if sibling not in files:
            raise FetchError(f"{top}/{rel} links to {target}, which llvm.json does not take")
        os.symlink(target, out)
    return n_headers


def fetch(m, os_name, dest, archive=None):
    asset = m["assets"][os_name]
    stamp = f"{os_name} {asset['sha256']}\n"
    try:
        with open(os.path.join(dest, STAMP), encoding="utf-8") as f:
            if f.read() == stamp:
                log(f"LLVM {m['version']} ({os_name}) is already there: {dest}")
                return
    except OSError:
        pass
    if os.path.lexists(dest) and not os.path.isfile(os.path.join(dest, STAMP)):
        if not os.path.isdir(dest) or os.listdir(dest):
            raise FetchError(f"{dest} is not empty and has no {STAMP}: it is not an LLVM this script fetched, and it "
                             "is left as it is. Give --dest a new or empty folder")
    parent = os.path.dirname(os.path.abspath(dest))
    os.makedirs(parent, exist_ok=True)
    tmp = dest + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    downloaded = None
    try:
        if archive:
            got = _sha256(archive)
            if got != asset["sha256"]:
                raise FetchError(f"{archive}: sha256 {got}, not llvm.json's {asset['sha256']} for {os_name}")
            log(f"using {archive} (sha256 checked)")
        else:
            downloaded = archive = dest + ".download"
            log(f"downloading {asset['url']}" + (f" ({asset['size'] >> 20} MB)" if asset.get("size") else ""))
            download(asset["url"], archive, asset["sha256"])
        os.makedirs(tmp)
        t0 = time.time()
        n = unpack(archive, asset, m["headers"], tmp)
        lic = os.path.join(tmp, "LICENSE.TXT")
        download(m["license"]["url"], lic, m["license"]["sha256"])
        with open(os.path.join(tmp, STAMP), "w", encoding="utf-8") as f:
            f.write(stamp)
        if os.path.isfile(os.path.join(dest, STAMP)):   # an LLVM this script fetched (another asset or version)
            shutil.rmtree(dest)
        elif os.path.isdir(dest):   # empty (checked above)
            os.rmdir(dest)
        os.replace(tmp, dest)
        log(f"LLVM {m['version']} ({os_name}): {', '.join(sorted(asset['files'].values()))}, {n} headers and "
            f"LICENSE.TXT in {dest} ({time.time() - t0:.0f}s to unpack)")
    except BaseException:
        shutil.rmtree(tmp, ignore_errors=True)
        raise
    finally:
        if downloaded and os.path.lexists(downloaded):
            os.unlink(downloaded)


def main(argv=None):
    p = argparse.ArgumentParser(prog="fetch_llvm.py", description=__doc__.split("\n")[1])
    p.add_argument("--os", choices=OSES, default=host_os(), help="the asset (default: this machine's)")
    p.add_argument("--dest", help="where the LLVM goes (default $FF7_NX_STORE/llvm/<version>)")
    p.add_argument("--archive", help="an already downloaded release archive (checked; kept)")
    p.add_argument("--manifest", default=MANIFEST, help=argparse.SUPPRESS)   # the tests' fake release
    try:
        a = p.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    try:
        with open(a.manifest, encoding="utf-8") as f:
            m = json.load(f)
    except (OSError, ValueError) as e:
        print(f"fetch_llvm: {a.manifest} could not be read: {e}", file=sys.stderr)
        return 1
    if not a.os:
        print(f"fetch_llvm: this machine is none of {', '.join(OSES)}: give --os", file=sys.stderr)
        return 64
    dest = a.dest
    if not dest:
        store = os.environ.get("FF7_NX_STORE")
        if not store:
            print("fetch_llvm: give --dest DIR (or set FF7_NX_STORE: tools/env.sh does)", file=sys.stderr)
            return 64
        dest = os.path.join(store, "llvm", m["version"])
    try:
        fetch(m, a.os, os.path.abspath(dest), a.archive)
    except FetchError as e:
        print(f"fetch_llvm: {e}", file=sys.stderr)
        return 1
    except OSError as e:   # an unreadable --archive, a full disk
        print(f"fetch_llvm: {e.filename + ': ' if e.filename else ''}{e.strerror or e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
