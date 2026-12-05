#!/usr/bin/env python3
"""Generates the launcher catalog tests' fixtures (no game bytes, no network): small 7th Heaven catalog XML files and
two PNG pictures. usage: make_catalog.py <outdir>   (writes <outdir>/catalog/*)"""
import os
import struct
import sys
import zlib
from xml.sax.saxutils import escape


def mod(id, name=None, author="", category="", desc="", tags=(), version="1.0", meta="0", date="", size="0",
        links=("iros://Url/https$example.test/a.iro",), reqs=(), preview="", notes="", link="https://example.test/info"):
    s = "    <Mod>\n      <ID>%s</ID>\n" % id
    if name is not None:
        s += "      <Name>%s</Name>\n" % escape(name)
    s += "      <Author>%s</Author>\n      <Category>%s</Category>\n      <Description>%s</Description>\n" % (
        escape(author), escape(category), escape(desc))
    s += "      <Link>%s</Link>\n      <MetaVersion>%s</MetaVersion>\n" % (escape(link), meta)
    if tags:
        s += "      <Tags>\n" + "".join("        <string>%s</string>\n" % escape(t) for t in tags) + "      </Tags>\n"
    for rid, rdesc in reqs:
        # a <Mod> inside a Requirement must not be read as a catalog mod
        s += "      <Requirement>\n        <ModID>%s</ModID>\n        <Description>%s</Description>\n" \
             "        <Mod><ID>decoy-%s</ID><Name>Decoy</Name></Mod>\n      </Requirement>\n" % (rid, escape(rdesc), rid)
    s += "      <LatestVersion>\n" + "".join("        <Link>%s</Link>\n" % escape(l) for l in links)
    s += "        <Version>%s</Version>\n        <ReleaseDate>%s</ReleaseDate>\n        <ReleaseNotes>%s</ReleaseNotes>\n" \
         "        <PreviewImage>%s</PreviewImage>\n        <DownloadSize>%s</DownloadSize>\n      </LatestVersion>\n    </Mod>\n" % (
        version, date, escape(notes), escape(preview), size)
    return s


def catalog(*mods):
    return '<?xml version="1.0" encoding="utf-8"?>\n<Catalog>\n  <Mods>\n' + "".join(mods) + "  </Mods>\n</Catalog>\n"


def png(w, h):
    """A w x h RGBA PNG with a horizontal gradient, built with zlib and struct only."""
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    row = b"\x00" + b"".join(bytes((x * 255 // max(1, w - 1), 40, 200, 255)) for x in range(w))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(row * h)) + chunk(b"IEND", b"")


def big_png(w, h):
    """A w x h solid PNG, compressed row by row (the raw pixels would be w*h*4 bytes)."""
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    z = zlib.compressobj(9)
    row = b"\x00" + bytes((10, 20, 30, 255)) * w
    data = b"".join(z.compress(row) for _ in range(h)) + z.flush()
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", data) + chunk(b"IEND", b"")


def main():
    out = os.path.join(sys.argv[1], "catalog")
    os.makedirs(out, exist_ok=True)

    def w(name, data):
        with open(os.path.join(out, name), "wb" if isinstance(data, bytes) else "w") as f:
            f.write(data)

    # catalog A: field coverage, a decoy, an empty ID, a nameless mod; "1,5" with a comma decimal
    w("a.xml", catalog(
        mod("AAAA0001", "Cloud Tifa Pack", "Ann", "Field Models", "Models for Cloud and Tifa", ("party", "hd"),
            version="1,5", meta="2", date="2024-05-01T10:00:00Z", size="2048", links=("iros://Url/https$example.test/c.iro",
            "iros://GDrive/abc123"), reqs=(("BBBB0001", "Needs the base pack"),), preview="https://example.test/p.png",
            notes="First release"),
        mod("AAAA0002", "Tifa Battle Models", "Bob", "Battle Models", "Tifa only", ("tifa",), version="2.0",
            date="2024-06-15T08:30:00"),
        mod("", "No ID"),
        mod("AAAA0003", None, "Cy", "Gameplay", "Nameless: the name is the ID", version="3.1"),
        mod("AAAA0004", "Old Mod", "Dee", "Media", "No release date at all", version="1.0", date="not a date"),
        mod("SAME0001", "Shared Mod", "Eve", "Gameplay", "In both catalogs", version="1.0", meta="1"),
        mod("SAME0002", "Shared Meta", "Eve", "Gameplay", "Same version, meta differs", version="2.0", meta="1"),
        mod("SAME0003", "Shared Low", "Eve", "Gameplay", "The other catalog is older", version="5.0", meta="9"),
        mod("ZZZZ0001", "alpha first", "Fay", "Zzz Unlisted", "A category the launcher does not know", version="1.0"),
        mod("ZZZZ0002", "Beta nocat", "Fay", "", "No category", version="1.0"),
    ))
    w("b.xml", catalog(
        mod("same0001", "Shared Mod (new)", "Eve", "Gameplay", "Higher version wins", version="1.1", meta="0"),
        mod("SAME0002", "Shared Meta (meta)", "Eve", "Gameplay", "Higher meta wins", version="2.0", meta="2"),
        mod("SAME0003", "Shared Low (old)", "Eve", "Gameplay", "Loses", version="4.0", meta="9"),
        mod("BBBB0001", "Base Pack", "Gus", "Miscellaneous", "The base", version="1.0"),
    ))
    w("root.xml", "<Foo><Mods><Mod><ID>x</ID></Mod></Mods></Foo>")
    w("broken.xml", "<Catalog><Mods><Mod>")
    w("wide4000.png", png(4000, 16))
    w("wide1600.png", png(1600, 8))
    w("huge.png", big_png(4200, 4000))   # 16.8 MP: over the 16 MP decode cap, a few KB on disk
    w("notpng.bin", b"not a picture")


if __name__ == "__main__":
    main()
