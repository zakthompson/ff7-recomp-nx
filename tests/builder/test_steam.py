"""builder/ff7nx/steam.py: Steam's folders on each platform, its libraryfolders.vdf, and the FF7 found in them."""
import ntpath
import os

from conftest import FAKE_EXE, make_data, write
from ff7nx import steam

NEW_VDF = r'''"libraryfolders"
{
	"0"
	{
		"path"		"/home/player/.local/share/Steam"
		"label"		""
		"contentid"		"1234567890"
		"totalsize"		"0"
		"update_clean_bytes_tally"		"0"
		"time_last_update_verified"		"0"
		"apps"
		{
			"228980"		"414123456"
		}
	}
	"1"
	{
		"path"		"D:\\SteamLibrary"
		"label"		"games \"two\""
		"apps"
		{
			"39140"		"12345678901"
		}
	}
}
'''

OLD_VDF = r'''"LibraryFolders"
{
	// written by an older Steam client
	"TimeNextStatsReport"		"1600000000"
	"ContentStatsID"		"-1234567890"
	"1"		"D:\\SteamLibrary"
}
'''


def usable(roots):
    """The folders of the copies that can be used."""
    return [c.path for c in steam.find_copies(roots) if c.install]


def test_parse_vdf_libraryfolders():
    new = steam.parse_vdf(NEW_VDF)
    assert new["libraryfolders"]["1"]["path"] == "D:\\SteamLibrary"   # one backslash: the escape is undone
    assert new["libraryfolders"]["1"]["label"] == 'games "two"'
    assert new["libraryfolders"]["1"]["apps"] == {"39140": "12345678901"}
    assert steam.libraries(new, "/home/player/.local/share/Steam") == [
        ("/home/player/.local/share/Steam", {"228980"}), ("D:\\SteamLibrary", {"39140"})]

    old = steam.parse_vdf(OLD_VDF)
    assert old["LibraryFolders"]["1"] == "D:\\SteamLibrary"
    # the old form lists no apps (None: the app's manifest file decides) and leaves out the Steam folder itself,
    # which is a library all the same (the first)
    assert steam.libraries(old, "/home/player/.local/share/Steam") == [
        ("/home/player/.local/share/Steam", None), ("D:\\SteamLibrary", None)]


def fake_ff7(game_dir):
    write(os.path.join(game_dir, "ff7", "resources", "ff7_1.02", "ff7_en"), FAKE_EXE)
    make_data(os.path.join(game_dir, "ff7", "workingdir", "data"))
    write(os.path.join(game_dir, "ff7", "workingdir", "ff7input.cfg"))


def vdf_for(libs):
    body = "".join(f'\t"{i}"\n\t{{\n\t\t"path"\t\t"{p.replace(chr(92), chr(92) * 2)}"\n\t\t"apps"\n\t\t{{\n'
                   + "".join(f'\t\t\t"{a}"\t\t"1"\n' for a in apps) + "\t\t}\n\t}\n"
                   for i, (p, apps) in enumerate(libs))
    return '"libraryfolders"\n{\n' + body + "}\n"


def test_usable_copy_on_second_library(tmp_path):
    root, lib2 = str(tmp_path / "Steam"), str(tmp_path / "SteamLibrary")
    write(os.path.join(root, "steamapps", "libraryfolders.vdf"),
          vdf_for([(root, ["228980"]), (lib2, ["39140", "228980"])]).encode())
    # a FF7 folder in the first library too, but Steam does not list the game there (a left-over copy): skipped
    fake_ff7(os.path.join(root, "steamapps", "common", "FINAL FANTASY VII"))
    fake_ff7(os.path.join(lib2, "steamapps", "common", "FINAL FANTASY VII"))
    assert usable([root]) == [os.path.join(lib2, "steamapps", "common", "FINAL FANTASY VII")]
    # the same Steam folder twice (two roots, one a link to the other): found once
    assert usable([root, root]) == [os.path.join(lib2, "steamapps", "common", "FINAL FANTASY VII")]


def test_usable_copy_skips_a_folder_that_fails_the_check(tmp_path):
    root = str(tmp_path / "Steam")
    write(os.path.join(root, "steamapps", "libraryfolders.vdf"), vdf_for([(root, ["39140"])]).encode())
    write(os.path.join(root, "steamapps", "common", "FINAL FANTASY VII", "ff7", "resources", "ff7_1.02", "ff7_en"),
          b"another release")
    assert usable([root]) == []
    assert usable([str(tmp_path / "no-steam-here")]) == []


def test_find_copies_names_an_unusable_copy(tmp_path):
    root, lib2 = str(tmp_path / "Steam"), str(tmp_path / "SteamLibrary")
    write(os.path.join(root, "steamapps", "libraryfolders.vdf"),
          vdf_for([(root, ["39140"]), (lib2, ["39140"])]).encode())
    old = os.path.join(root, "steamapps", "common", "FINAL FANTASY VII")   # the first library: the 2013 Edition
    write(os.path.join(old, "ff7_en.exe"), b"2013 edition exe")
    new = os.path.join(lib2, "steamapps", "common", "FINAL FANTASY VII")
    fake_ff7(new)
    good, bad = steam.find_copies([root])   # the usable one first, though Steam lists it second
    assert (good.path, good.install.root, good.reason) == (new, new, "")
    assert (bad.path, bad.install) == (old, None) and "2013 Edition" in bad.reason
    assert usable([root]) == [new]


def test_find_copies_names_a_copy_that_cannot_be_read(tmp_path, monkeypatch):
    root = str(tmp_path / "Steam")
    write(os.path.join(root, "steamapps", "libraryfolders.vdf"), vdf_for([(root, ["39140"])]).encode())
    game = os.path.join(root, "steamapps", "common", "FINAL FANTASY VII")
    fake_ff7(game)

    def unreadable(path):
        raise PermissionError(13, "Permission denied")

    monkeypatch.setattr(steam.check, "check_install", unreadable)
    assert steam.find_copies([root]) == [steam.Copy(game, None, f"{game} could not be read (Permission denied).")]


def test_usable_copy_old_vdf_uses_the_app_manifest(tmp_path):
    root = str(tmp_path / "Steam")
    write(os.path.join(root, "steamapps", "libraryfolders.vdf"), OLD_VDF.encode())
    write(os.path.join(root, "steamapps", "appmanifest_39140.acf"), b'"AppState"\n{\n}\n')
    fake_ff7(os.path.join(root, "steamapps", "common", "FINAL FANTASY VII"))
    assert usable([root]) == [os.path.join(root, "steamapps", "common", "FINAL FANTASY VII")]


def test_steam_roots_windows_registry_then_default():
    asked = []

    def registry(key, value):
        asked.append((key, value))
        return "d:/games/steam"

    env = {"ProgramFiles(x86)": r"C:\Program Files (x86)"}
    assert steam.steam_roots("win32", env, r"C:\Users\player", registry=registry) == [
        r"d:\games\steam", r"C:\Program Files (x86)\Steam"]
    assert asked == [(r"Software\Valve\Steam", "SteamPath")]
    # the registry names the default folder (in other case): listed once
    same = steam.steam_roots("win32", {"PROGRAMFILES(X86)": r"C:\Program Files (x86)"}, r"C:\Users\player",
                             registry=lambda k, v: "c:/program files (x86)/steam")
    assert same == [r"c:\program files (x86)\steam"]
    # no Steam in the registry
    assert steam.steam_roots("win32", env, r"C:\Users\player", registry=lambda k, v: None) == [
        ntpath.join(r"C:\Program Files (x86)", "Steam")]


def test_steam_roots_linux_flatpak():
    assert steam.steam_roots("linux", {}, "/home/player") == [
        "/home/player/.steam/steam", "/home/player/.local/share/Steam",
        "/home/player/.var/app/com.valvesoftware.Steam/.local/share/Steam"]


def test_steam_roots_macos():
    assert steam.steam_roots("darwin", {}, "/Users/player") == ["/Users/player/Library/Application Support/Steam"]
