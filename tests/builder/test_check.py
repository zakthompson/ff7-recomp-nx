import os
import shutil
import sys

import pytest

from conftest import FAKE_EXE, make_data, sha1, write
from ff7nx import check
from ff7nx.check import InputError, check_install


def test_check_steam_layout_accepted(steam_install):
    i = check_install(str(steam_install))
    assert i.layout == "steam"
    assert i.sha1 == sha1(FAKE_EXE)
    assert i.exe.endswith(os.path.join("ff7_1.02", "ff7_en"))
    assert i.data.endswith(os.path.join("workingdir", "data"))
    assert i.cfg == os.path.join(os.path.dirname(i.data), "ff7input.cfg")


def test_missing_pad_configuration_is_refused(steam_install):
    cfg = steam_install / "ff7" / "workingdir" / "ff7input.cfg"
    os.unlink(cfg)
    with pytest.raises(check.InputError) as e:
        check.check_install(str(steam_install))
    assert str(e.value) == (f"The pad configuration {cfg} was not found beside the game's data folder. "
                            "Is this the FINAL FANTASY VII (Steam) folder?")


def test_check_none_found(tmp_path):
    with pytest.raises(InputError) as e:
        check_install(str(tmp_path))
    assert str(e.value) == (f"No ff7_en game file was found under {tmp_path}. The builder needs FINAL FANTASY VII "
                            "as sold on Steam today (ff7/resources/ff7_1.02/ff7_en).")


def test_check_search_layout_found(tmp_path):
    write(str(tmp_path / "GOG Games" / "FF7" / "ff7_en.exe"), FAKE_EXE)
    make_data(str(tmp_path / "Other" / "stuff" / "Data"))
    write(str(tmp_path / "Other" / "stuff" / "ff7input.cfg"))
    i = check_install(str(tmp_path))
    assert i.layout == "search"
    assert i.exe.endswith("ff7_en.exe")
    assert i.data.endswith(os.path.join("stuff", "Data"))


def test_check_gog_hash_refused(tmp_path):
    write(str(tmp_path / "GOG" / "ff7_en.exe"), b"some other release")
    make_data(str(tmp_path / "GOG" / "data"))
    with pytest.raises(InputError) as e:
        check_install(str(tmp_path))
    assert "not the Steam 1.02 release" in str(e.value)
    assert sha1(b"some other release") in str(e.value)
    assert "report its SHA-1" in str(e.value)


def test_check_text_mode_diagnosed(steam_install):
    exe = steam_install / "ff7" / "resources" / "ff7_1.02" / "ff7_en"
    exe.write_bytes(b"text mode copy")
    with pytest.raises(InputError) as e:
        check_install(str(steam_install))
    assert str(e.value) == f"{exe} is the right file, but it was damaged while being copied (sent as text). Copy it again."


def test_check_2013_detected(tmp_path):
    write(str(tmp_path / "ff7_en.exe"), b"2013 edition exe")
    make_data(str(tmp_path / "data"))
    with pytest.raises(InputError) as e:
        check_install(str(tmp_path))
    assert str(e.value) == (f"{tmp_path} is FINAL FANTASY VII - 2013 Edition, the older Steam version. The builder "
                            "needs the current Steam release.")


def test_check_2013_detected_by_launcher(tmp_path):
    write(str(tmp_path / "FF7_Launcher.exe"))
    write(str(tmp_path / "ff7_en.exe"), b"anything")
    with pytest.raises(InputError, match="2013 Edition"):
        check_install(str(tmp_path))


def test_check_missing_lists_all(steam_install):
    data = steam_install / "ff7" / "workingdir" / "data"
    os.remove(data / "field" / "char.lgp")
    os.remove(data / "sound" / "audio.dat")
    with pytest.raises(InputError) as e:
        check_install(str(steam_install))
    assert str(e.value) == (f"The game's data folder {data} is incomplete. "
                            "Missing: field/char.lgp, sound/audio.dat.")


def test_check_empty_file_counts_missing(steam_install):
    data = steam_install / "ff7" / "workingdir" / "data"
    (data / "field" / "char.lgp").write_bytes(b"")
    with pytest.raises(InputError, match="Missing: field/char.lgp"):
        check_install(str(steam_install))


def test_check_case_insensitive(tmp_path):
    root = tmp_path / "game"
    write(str(root / "FF7" / "Resources" / "FF7_1.02" / "FF7_EN"), FAKE_EXE)
    data = root / "FF7" / "WorkingDir" / "Data"
    make_data(str(data), skip=("field/char.lgp",))
    # one casing of the folder only (a case-sensitive filesystem would otherwise hold both field/ and FIELD/)
    os.rename(data / "field", data / "FIELD")
    write(str(data / "FIELD" / "Char.LGP"))
    write(str(data.parent / "ff7input.cfg"))
    assert sorted(os.listdir(data / "FIELD")) == ["Char.LGP", "flevel.lgp"]
    i = check_install(str(root))
    assert i.layout == "steam"


def test_check_spaces_and_unicode(tmp_path):
    root = tmp_path / "FINAL FANTASY VII Öß Steam"
    write(str(root / "ff7" / "resources" / "ff7_1.02" / "ff7_en"), FAKE_EXE)
    make_data(str(root / "ff7" / "workingdir" / "data"))
    write(str(root / "ff7" / "workingdir" / "ff7input.cfg"))
    assert check_install(str(root)).layout == "steam"


@pytest.mark.skipif(not os.environ.get("FF7_INSTALL"), reason="FF7_INSTALL is not set (the real install)")
def test_check_real_install(monkeypatch):
    # the real hash is under test here, not the fake exe's
    real = "ac306ae92615af75ff36bba6347c67ca1284151d"
    monkeypatch.setattr(check, "STEAM_102_SHA1", real)
    monkeypatch.setattr(check, "TEXT_MODE_SHA1", "31fe8ea66cc70fe01b75b07cce0060bfd0d6347b")
    monkeypatch.setattr(check, "SHA1_2013_PREFIX", "1c9a6f4b6f55")
    i = check_install(os.environ["FF7_INSTALL"])
    assert i.layout == "steam"
    assert i.sha1 == real


@pytest.mark.skipif(sys.platform == "win32", reason="chmod(0) leaves a file readable on Windows")
def test_check_unreadable_exe_refused(steam_install):
    exe = steam_install / "ff7" / "resources" / "ff7_1.02" / "ff7_en"
    exe.chmod(0)
    try:
        with pytest.raises(InputError) as e:
            check_install(str(steam_install))
    finally:
        exe.chmod(0o644)
    assert f"{exe} could not be read" in str(e.value) and "\n" not in str(e.value)
