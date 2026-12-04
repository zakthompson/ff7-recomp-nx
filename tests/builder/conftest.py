"""Builder tests: <root>/builder on sys.path, and a fake FF7 install of tiny synthetic files (no game bytes)."""
import hashlib
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "builder"))

from ff7nx import check  # noqa: E402

FAKE_EXE = b"synthetic ff7_en stand-in, not game bytes\n"


def sha1(b):
    return hashlib.sha1(b).hexdigest()


def write(path, data=b"x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def make_data(data_dir, skip=()):
    for rel in check.REQUIRED:
        if rel not in skip:
            write(os.path.join(data_dir, *rel.split("/")), b"lgp")


@pytest.fixture(autouse=True)
def fake_hashes(monkeypatch):
    """The checks' hash constants stand for the fake exe's hashes."""
    monkeypatch.setattr(check, "STEAM_102_SHA1", sha1(FAKE_EXE))
    monkeypatch.setattr(check, "TEXT_MODE_SHA1", sha1(b"text mode copy"))
    monkeypatch.setattr(check, "SHA1_2013_PREFIX", sha1(b"2013 edition exe")[:12])


@pytest.fixture
def steam_install(tmp_path):
    """A fake Steam layout; returns its root."""
    root = tmp_path / "FINAL FANTASY VII Steam Edition"
    write(str(root / "ff7" / "resources" / "ff7_1.02" / "ff7_en"), FAKE_EXE)
    make_data(str(root / "ff7" / "workingdir" / "data"))
    return root
