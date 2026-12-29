#!/usr/bin/env python3
"""The builder app's icon files, builder/icon/ff7-recomp-nx.{icns,ico,png}, drawn from docs/images/icon.svg. They are
tracked: run this again only when the picture changes, on a Mac (iconutil makes the .icns).

usage: "$FF7_NX_STORE/venv-gui/bin/python3" tools/release/make_icons.py      (tools/nx/gui_venv.sh makes that Python)

  .icns  the .app's. As Apple's grid has it, the picture fills 824 of 1024 pixels: a full one looks bigger than its
         neighbours in the Dock
  .ico   the .exe's, in every size Windows asks for
  .png   the open window's (256 pixels), read by the window itself: the package has no Qt parts for the others
"""
import os
import struct
import subprocess
import sys
import tempfile

os.environ["QT_QPA_PLATFORM"] = "offscreen"

from PySide6.QtCore import QBuffer, QRectF, Qt  # noqa: E402
from PySide6.QtGui import QGuiApplication, QImage, QPainter, QPainterPath  # noqa: E402
from PySide6.QtSvg import QSvgRenderer  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SVG = os.path.join(ROOT, "docs", "images", "icon.svg")
OUT = os.path.join(ROOT, "builder", "icon", "ff7-recomp-nx")
RADIUS = 16 / 72   # the SVG's rounded corners, which are a clip path, and QtSvg knows no clip paths
ICO_SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)


def draw(size, fill=1.0) -> bytes:
    """The picture as a PNG of size x size pixels, over the middle fill of it."""
    big = size * 4   # drawn larger and scaled down: small sizes keep their details
    image = QImage(big, big, QImage.Format.Format_ARGB32_Premultiplied)
    image.fill(Qt.GlobalColor.transparent)
    area = QRectF(big * (1 - fill) / 2, big * (1 - fill) / 2, big * fill, big * fill)
    corners = QPainterPath()
    corners.addRoundedRect(area, area.width() * RADIUS, area.height() * RADIUS)
    painter = QPainter(image)
    painter.setRenderHint(QPainter.RenderHint.Antialiasing)
    painter.setClipPath(corners)
    QSvgRenderer(SVG).render(painter, area)
    painter.end()
    image = image.scaled(size, size, mode=Qt.TransformationMode.SmoothTransformation)
    buffer = QBuffer()
    buffer.open(QBuffer.OpenModeFlag.WriteOnly)
    image.save(buffer, "PNG")
    return bytes(buffer.data())


def write(path, data):
    with open(path, "wb") as f:
        f.write(data)


def main():
    app = QGuiApplication(sys.argv[:1])   # noqa: F841  Qt draws only while there is one
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    write(OUT + ".png", draw(256))
    images = [draw(s) for s in ICO_SIZES]
    head, at = struct.pack("<3H", 0, 1, len(images)), 6 + 16 * len(images)
    for size, png in zip(ICO_SIZES, images):
        head += struct.pack("<4B2H2I", size % 256, size % 256, 0, 0, 1, 32, len(png), at)   # 0 means 256
        at += len(png)
    write(OUT + ".ico", head + b"".join(images))
    with tempfile.TemporaryDirectory(suffix=".iconset") as folder:
        for size in (16, 32, 128, 256, 512):
            write(os.path.join(folder, f"icon_{size}x{size}.png"), draw(size, 824 / 1024))
            write(os.path.join(folder, f"icon_{size}x{size}@2x.png"), draw(size * 2, 824 / 1024))
        subprocess.run(["iconutil", "-c", "icns", folder, "-o", OUT + ".icns"], check=True)


if __name__ == "__main__":
    main()
