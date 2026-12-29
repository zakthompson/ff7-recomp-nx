"""builder/ff7nx/settings.py: the data folder, last.json and the clean-up of what a player types."""
import json
import ntpath
import os

import pytest

from ff7nx import settings


def test_data_dir_and_folders():
    assert settings.data_dir("darwin", {}, "/Users/player") == "/Users/player/Library/Application Support/ff7-recomp-nx"
    assert settings.data_dir("win32", {"localappdata": r"C:\L"}, r"C:\Users\player") == r"C:\L\ff7-recomp-nx"
    assert settings.data_dir("linux", {"XDG_DATA_HOME": "relative"}, "/home/player") == \
        "/home/player/.local/share/ff7-recomp-nx"
    assert settings.data_dir("win32", {"LOCALAPPDATA": r"C:\Users\player\AppData\Local"}, r"C:\Users\player") == \
        r"C:\Users\player\AppData\Local\ff7-recomp-nx"
    assert settings.data_dir("linux", {}, "/home/player") == "/home/player/.local/share/ff7-recomp-nx"
    assert settings.data_dir("linux", {"XDG_DATA_HOME": "/data/player"}, "/home/player") == "/data/player/ff7-recomp-nx"
    j = os.path.join
    assert settings.folders("dd", "switch2") == (j("dd", "out"), j("dd", "work"))
    assert settings.folders("dd", "switch1") == (j("dd", "out-switch1"), j("dd", "work-switch1"))
    assert settings.folders(r"C:\dd", "switch1", ntpath.join) == (r"C:\dd\out-switch1", r"C:\dd\work-switch1")


def test_clean_path_and_drive_root():
    assert settings.clean_path(' "~/My Games" ', "linux", "/home/player") == "/home/player/My Games"
    assert settings.clean_path(r"& 'E:'", "win32", r"C:\Users\player") == "E:\\"
    # PowerShell's drag and drop, with the space it leaves
    assert settings.clean_path("& 'C:\\Games\\FINAL FANTASY VII' ", "win32", r"C:\Users\player") == \
        r"C:\Games\FINAL FANTASY VII"
    assert settings.clean_path('"E:"', "win32", r"C:\Users\player") == "E:\\"
    assert settings.drive_root("E:") == "E:\\" and settings.drive_root("e:") == "e:\\"
    assert settings.drive_root("E:\\") == "E:\\" and settings.drive_root(r"E:\SD") == r"E:\SD"
    assert settings.drive_root("/media/card") == "/media/card"


@pytest.mark.parametrize("typed, out", [
    ("192.0.2.20:5000", "192.0.2.20:5000"), (" ftp://192.0.2.20:5000/ ", "192.0.2.20:5000"),
    ("FTP://192.0.2.20 : 5000", "192.0.2.20:5000"), ("", None), ("192.0.2.20", None), ("192.0.2.20:0", None),
    ("192.0.2.20:²", None), ("192.0.2.20\0:5000", None), ("a\0b:5000", None),
])
def test_clean_address(typed, out):
    assert settings.clean_address(typed) == out


def _write(dd, data):
    os.makedirs(dd, exist_ok=True)
    with open(os.path.join(dd, "last.json"), "wb") as f:
        f.write(data if isinstance(data, bytes) else json.dumps(data).encode())


def test_no_file(tmp_path):
    assert settings.load(str(tmp_path / "none")) == {}


def test_answers_of_02x(tmp_path):
    old = {"ff7": "G", "target": "ftp", "ftp": "192.0.2.20:5000", "languages": "fr"}
    _write(str(tmp_path), old)
    assert settings.load(str(tmp_path)) == {**old, "console": "switch2"}


@pytest.mark.parametrize("data", [b"\xff{", b"[]", b"", b"null", b"[" * 100000, b'"ff7"'])
def test_broken_file(tmp_path, data):
    _write(str(tmp_path), data)
    assert settings.load(str(tmp_path)) == {}


def test_broken_or_odd_file(tmp_path):
    dd = str(tmp_path)
    _write(dd, {"console": "wii", "ff7": "G", "target": "sd", "sd": "S", "ftp": "192.0.2.20", "languages": 5,
                "more": 1})
    assert settings.load(dd) == {"ff7": "G", "target": "sd", "sd": "S"}
    _write(dd, {"console": "switch1", "ff7": 3, "target": "usb", "sd": ["x"], "ftp": 5, "languages": "xx, FR ,fr"})
    assert settings.load(dd) == {"console": "switch1", "languages": "fr"}
    _write(dd, {"console": None, "ff7": "a\0b", "languages": "xx"})
    assert settings.load(dd) == {}


def test_no_console_is_switch2_only_in_a_usable_file(tmp_path):
    dd = str(tmp_path)
    _write(dd, {"ff7": "G", "target": "sd", "ftp": "192.0.2.20:5000"})   # no folder for its target
    assert "console" not in settings.load(dd)
    _write(dd, {"languages": "en"})
    assert "console" not in settings.load(dd)


def test_both_targets_are_kept(tmp_path):
    dd = str(tmp_path / "new")
    answers = {"console": "switch1", "ff7": "G", "target": "ftp", "sd": "L'été 日本", "ftp": "192.0.2.20:5000",
               "languages": "en,fr"}
    settings.save(dd, answers)
    assert settings.load(dd) == answers
    assert os.listdir(dd) == ["last.json"]


def test_save_writes_only_what_has_a_value(tmp_path):
    dd = str(tmp_path)
    settings.save(dd, {"console": "", "ff7": "G", "target": "sd", "sd": "S", "ftp": "", "languages": ("en", "de"),
                       "other": "x"})
    with open(os.path.join(dd, "last.json"), encoding="utf-8") as f:
        assert json.load(f) == {"ff7": "G", "target": "sd", "sd": "S", "languages": "en,de"}


def test_the_saved_files_format_is_02s(tmp_path):
    """0.2.2, run again after this one, reads last.json: these names, and every value as text."""
    dd = str(tmp_path)
    settings.save(dd, {"console": "switch1", "ff7": "G", "target": "sd", "sd": "S", "ftp": "192.0.2.20:5000",
                       "languages": ("en", "fr")})
    with open(os.path.join(dd, settings.LAST), encoding="utf-8") as f:
        assert json.load(f) == {"console": "switch1", "ff7": "G", "target": "sd", "sd": "S",
                                "ftp": "192.0.2.20:5000", "languages": "en,fr"}
    assert settings.LAST == "last.json"
