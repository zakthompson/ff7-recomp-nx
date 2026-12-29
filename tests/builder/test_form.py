"""builder/ff7nx/form.py: the window's rules (what is valid, what is said, the command line)."""
import collections
import os

import pytest

import ff7nx_build
from conftest import FAKE_EXE, make_data, write
from ff7nx import check, form, settings, steam
from ff7nx.form import Answers, Field

NOT_FOUND = ("The game wasn't found. In Steam, right-click FINAL FANTASY VII, choose Manage > Browse local files, "
             "then choose that folder here.")
BAD_ADDRESS = "Type the address the FTP app on your console shows, such as 192.0.2.20:5000."
GONE = "The SD card isn't in this computer, or it has another name now."
ODD_CARD = "This doesn't look like a Switch's SD card, but you can use it."
OLD = "This is the 2013 edition, the older Steam version. The builder needs the current Steam release."
Usage = collections.namedtuple("Usage", "total used free")
GB, MB = 10 ** 9, 10 ** 6


def game(root):
    write(str(root / "ff7" / "resources" / "ff7_1.02" / "ff7_en"), FAKE_EXE)
    make_data(str(root / "ff7" / "workingdir" / "data"))
    write(str(root / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return str(root)


def usable(path):
    return steam.Copy(path, check.check_install(path), "")


# ---- the first page -------------------------------------------------------------------------------------------
def test_first_time_no_console(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    copy = usable(str(steam_install))
    a = form.first_answers({}, [copy])
    assert (a.ff7, a.console, a.target, a.languages) == (copy.path, "", "sd", ("en",))
    assert (a.sd, a.ftp) == ("", "")


def test_first_answers_skips_unusable_copies():
    bad, good = steam.Copy("B", None, "why"), steam.Copy("G", object(), "")
    assert form.first_answers({}, [good, bad]).ff7 == "G"
    assert form.first_answers({}, [bad]).ff7 == ""


def test_first_answers_of_02x(tmp_path):
    saved = {"console": "switch2", "ff7": str(tmp_path), "target": "ftp", "ftp": "192.0.2.20:5000", "languages": "fr"}
    a = form.first_answers(saved, [steam.Copy("other", object(), "")])
    assert a == Answers(ff7=str(tmp_path), console="switch2", target="ftp", ftp="192.0.2.20:5000",
                        languages=("en", "fr"))


def test_first_answers_a_game_that_moved(tmp_path):
    gone = str(tmp_path / "gone")
    assert form.first_answers({"ff7": gone}, [steam.Copy("G", object(), "")]).ff7 == "G"
    assert form.first_answers({"ff7": gone}, []).ff7 == gone   # check_game then says why


# ---- the game -------------------------------------------------------------------------------------------------
def test_found_in_steam(tmp_path):
    g = game(tmp_path / "g")
    assert form.check_game(g, [usable(g)]) == Field(True, "✓ Found in Steam")
    assert form.check_game(g + os.sep, [usable(g)]) == Field(True, "✓ Found in Steam")


def test_chosen_and_usable(tmp_path):
    g = game(tmp_path / "g")
    assert form.check_game(g, []) == Field(True, "✓ This is the right version")


def test_nothing_found():
    assert form.check_game("", []) == Field(False, NOT_FOUND)
    assert form.check_game("  ", []) == Field(False, NOT_FOUND)


def test_an_empty_field_while_steam_has_the_game(tmp_path):
    g = game(tmp_path / "g")
    copies = [usable(g), steam.Copy("B", None, "why")]
    text = f"Choose the folder of the game. Steam has it in {g}."
    assert form.check_game("", copies) == Field(False, text)
    assert form.check_game(" ", copies) == Field(False, text)


def test_unusable_steam_copy_is_named(tmp_path):
    root = tmp_path / "FINAL FANTASY VII"
    write(str(root / "ff7_en.exe"), b"2013 edition exe")
    with pytest.raises(check.InputError) as e:
        check.check_install(str(root))
    copy = steam.Copy(str(root), None, str(e.value), e.value.short)
    assert "2013 Edition" in copy.reason and str(root) not in copy.short
    # the field is empty, so the folder is named
    assert form.check_game("", [copy]) == Field(False, f"Steam has the game in {root}, but it can't be used. {OLD}")
    assert form.check_game("", [steam.Copy("B", None, "B can't be read.")]) == Field(False, "B can't be read.")


VERIFY = ("In Steam, open the game's Properties > Installed Files, choose \"Verify integrity of game files\", ")


def unusable(root):
    """Steam's copy at root as find_copies gives it when it can't be used."""
    with pytest.raises(check.InputError) as e:
        check.check_install(root)
    return steam.Copy(root, None, str(e.value), e.value.short)


def test_steams_copy_without_the_games_exe(tmp_path):
    """Not "The game isn't in this folder ... choose that folder here": it is the folder Steam has it in."""
    root = tmp_path / "FINAL FANTASY VII"
    g = game(root)
    os.unlink(root / "ff7" / "resources" / "ff7_1.02" / "ff7_en")
    copy = unusable(g)
    said = Field(False, f"Steam's copy in {g} isn't complete. {VERIFY}then come back here.")
    assert form.check_game("", [copy]) == said   # the field is empty
    assert form.check_game(g, [copy]) == said    # it holds that folder: chosen, or last time's
    assert form.check_game(g + os.sep, [copy]) == said
    # another folder without the exe is the player's own choice
    other = tmp_path / "other"
    other.mkdir()
    assert form.check_game(str(other), [copy]) == Field(False, check.NOT_HERE)


def test_steams_copy_without_its_pad_configuration(tmp_path):
    root = tmp_path / "FINAL FANTASY VII"
    g = game(root)
    os.unlink(root / "ff7" / "workingdir" / "ff7input.cfg")
    why = f"The game's file ff7input.cfg is missing. {VERIFY}then start the game once and come back here."
    assert form.check_game("", [unusable(g)]) == Field(False, f"Steam has the game in {g}, but it can't be used. {why}")
    assert form.check_game(g, [unusable(g)]) == Field(False, why)


def test_a_game_that_cannot_be_used(tmp_path, monkeypatch, caplog):
    """The short text beside the field, which shows the path; the full one in the window's log, for a bug report."""
    write(str(tmp_path / "ff7_en.exe"), b"2013 edition exe")
    caplog.set_level("INFO", "ff7nx.window")
    assert form.check_game(str(tmp_path), []) == Field(False, OLD)
    assert f"{tmp_path} is FINAL FANTASY VII - 2013 Edition" in caplog.text

    def without(path):
        raise check.InputError("only a full text")

    monkeypatch.setattr(check, "check_install", without)
    assert form.check_game("G", []) == Field(False, "only a full text")


def test_a_folder_that_cannot_be_read(monkeypatch):
    def refuse(path):
        raise PermissionError(13, "Permission denied")

    monkeypatch.setattr(check, "check_install", refuse)
    assert form.check_game("G", []) == Field(False, "G could not be read (Permission denied).")


def test_a_folder_whose_name_is_no_text():
    """A lone surrogate, which last.json can hold: the system calls refuse it with a ValueError on some systems."""
    field = form.check_game("/x\ud800", [])
    assert not field.ok and field.text


def test_a_name_the_system_calls_refuse(monkeypatch):
    def refuse(path):
        raise UnicodeEncodeError("utf-8", path, 1, 2, "surrogates not allowed")

    monkeypatch.setattr(check, "check_install", refuse)
    assert form.check_game("G", []) == Field(False, "G could not be read.")


# ---- the target -----------------------------------------------------------------------------------------------
def test_no_card_chosen(tmp_path):
    assert form.check_target(Answers(), str(tmp_path / "out")) == Field(False, "Choose the SD card.")


def test_card_is_not_there(tmp_path):
    a = Answers(sd=str(tmp_path / "unplugged"))
    assert form.check_target(a, str(tmp_path / "out")) == Field(False, GONE)


def test_odd_card_can_be_used(tmp_path):
    assert form.check_target(Answers(sd=str(tmp_path)), str(tmp_path / "out")) == Field(True, ODD_CARD)


@pytest.mark.parametrize("name", ["switch", "Atmosphere", "SWITCH"])
def test_a_switch_card(tmp_path, name):
    (tmp_path / "card" / name).mkdir(parents=True)
    assert form.check_target(Answers(sd=str(tmp_path / "card")), str(tmp_path / "out")) == Field(True, "")


def test_the_builders_own_folder(tmp_path):
    (tmp_path / "out" / "sd").mkdir(parents=True)
    for sd in ("out", os.path.join("out", "sd")):
        assert form.check_target(Answers(sd=str(tmp_path / sd)), str(tmp_path / "out")) == \
            Field(False, "Choose the SD card, not the builder's own folder.")


def test_a_card_that_cannot_be_listed(tmp_path, monkeypatch):
    def refuse(path):
        raise PermissionError(13, "Permission denied")

    monkeypatch.setattr(form.os, "listdir", refuse)
    assert form.check_target(Answers(sd=str(tmp_path)), str(tmp_path / "out")) == Field(True, "")


def test_a_card_pulled_during_the_check(tmp_path, monkeypatch):
    def gone(path, folder):
        raise OSError(21, "The device is not ready")

    monkeypatch.setattr(form.sdcopy, "inside", gone)
    assert form.check_target(Answers(sd=str(tmp_path)), str(tmp_path / "out")) == Field(False, GONE)


@pytest.mark.parametrize("address", ["", "192.0.2.20", "192.0.2.20:x", "my console:5000"])
def test_bad_address(address):
    assert form.check_target(Answers(target="ftp", ftp=address), "out") == Field(False, BAD_ADDRESS)


def test_good_address():
    assert form.check_target(Answers(target="ftp", ftp="ftp://192.0.2.20:5000/"), "out") == Field(True, "")


# ---- space ----------------------------------------------------------------------------------------------------
@pytest.fixture
def space(tmp_path, monkeypatch):
    """A game whose data is 3 GB in en and 1 GB in fr (sizes claimed, not written), a card and an out."""
    g = game(tmp_path / "g")
    install = check.check_install(g)
    big = {"en": os.path.join(install.data, "lang-en", "big"), "fr": os.path.join(install.data, "lang-fr", "big")}
    for p in big.values():
        write(p, b"")
    sizes = {big["en"]: 3 * GB, big["fr"]: GB}
    monkeypatch.setattr(form, "_size", lambda p: sizes.get(p, 0))
    (tmp_path / "card").mkdir()
    dd = tmp_path / "data folder"
    out = str(dd / "out")
    free = {"pc": 100 * GB, "card": 100 * GB}

    def usage(path):
        return Usage(0, 0, free["card" if path == str(tmp_path / "card") else "pc"])

    class S:
        pass

    s = S()
    s.install, s.out, s.free, s.dd, s.tmp = install, out, free, dd, tmp_path
    s.a = Answers(ff7=g, console="switch2", sd=str(tmp_path / "card"))
    s.check = lambda a=None: form.check_space(a or s.a, install, out, usage=usage)
    return s


def pc(need, free):
    return f"About {need} GB is needed on this computer, {free} GB is free."


def card(need, free):
    return f"About {need} GB is needed on the SD card, {free} GB is free."


def test_enough_space(space):
    assert space.check() == ""


def test_little_space_on_this_computer(space):
    space.free["pc"] = 1_960_000_000
    assert space.check() == pc(2, "1.9")   # never rounded up to what is needed
    (space.dd / "work" / "lift").mkdir(parents=True)
    assert space.check() == ""
    space.free["pc"] = 900 * MB
    assert space.check() == pc(1, "0.9")


def test_the_work_folder_is_the_consoles(space):
    (space.dd / "work" / "lift").mkdir(parents=True)
    space.free["pc"] = GB
    one = Answers(console="switch1", target="ftp")
    out = str(space.dd / "out-switch1")
    assert form.check_space(one, space.install, out, usage=lambda p: Usage(0, 0, space.free["pc"])) == pc(2, "1.0")


def test_game_on_another_drive(space, monkeypatch):
    monkeypatch.setattr(form, "_device", lambda p: 1 if p == space.install.data else 2)
    space.free["pc"] = 4 * GB
    assert space.check() == pc(5, "4.0")   # 2 GB and en's 3 GB
    assert space.check(Answers(console="switch2", target="ftp", languages=("en", "fr"))) == pc(6, "4.0")


def test_a_rebuild_on_another_drive_has_its_copy_already(space, monkeypatch):
    monkeypatch.setattr(form, "_device", lambda p: 1 if p == space.install.data else 2)
    space.free["pc"] = 4 * GB
    staged = space.dd / "out" / "sd" / "ff7-recomp-nx" / "game"
    staged.mkdir(parents=True)
    assert space.check() == pc(5, "4.0")   # a game folder without its data is no copy
    (staged / "data").mkdir()
    assert space.check() == ""
    space.free["pc"] = GB
    assert space.check() == pc(2, "1.0")


def test_device_of_a_folder_not_yet_made(tmp_path):
    assert form._device(str(tmp_path / "a" / "b")) == os.stat(tmp_path).st_dev


def test_little_space_on_the_card(space):
    space.free["card"] = 3 * GB
    assert space.check() == card(4, "3.0")   # en's 3 GB and 200 MB
    space.free["card"] = 3 * GB + 200 * MB
    assert space.check() == ""
    assert space.check(Answers(console="switch2", sd=space.a.sd, languages=("en", "fr"))) == card(5, "3.2")


def test_card_that_has_the_game(space):
    (space.tmp / "card" / "ff7-recomp-nx" / "Game").mkdir(parents=True)
    space.free["card"] = 200 * MB
    assert space.check() == ""
    space.free["card"] = 199 * MB
    assert space.check() == card(1, "0.1")


def test_little_space_on_both(space):
    space.free.update(pc=0, card=GB)
    assert space.check() == f"{pc(2, '0.0')} {card(4, '1.0')}"


def test_what_is_known_is_said(space):
    """The card's measurement fails: this computer has too little room all the same."""
    def usage(path):
        if path == space.a.sd:
            raise OSError(5, "I/O error")
        return Usage(0, 0, 0)

    assert form.check_space(space.a, space.install, space.out, usage=usage) == pc(2, "0.0")


def test_wifi_does_not_measure_the_card(space):
    space.free["card"] = 0
    assert space.check(Answers(console="switch2", target="ftp", sd=space.a.sd)) == ""


def test_no_card_is_not_measured(space):
    space.free["card"] = 0
    assert space.check(Answers(console="switch2")) == ""
    assert space.check(Answers(console="switch2", sd=str(space.tmp / "unplugged"))) == ""


def test_a_failed_measurement_never_blocks(space, monkeypatch):
    def fail(path):
        raise OSError(5, "I/O error")

    assert form.check_space(space.a, space.install, space.out, usage=fail) == ""
    space.free["card"] = 0
    monkeypatch.setattr(form, "_size", fail)
    assert space.check() == ""
    gone = check.Install(space.install.root, space.install.exe, str(space.tmp / "gone"), "", "steam")
    assert form.check_space(space.a, gone, space.out, usage=lambda p: Usage(0, 0, 0)) == ""


def test_real_sizes(tmp_path):
    write(str(tmp_path / "data" / "a"), b"12345")
    write(str(tmp_path / "data" / "lang-fr" / "b"), b"123")
    assert form._data_size(str(tmp_path / "data"), ("en",)) == 5
    assert form._data_size(str(tmp_path / "data"), ("en", "fr")) == 8


# ---- Build ----------------------------------------------------------------------------------------------------
def test_ready_needs_all():
    ok, no = Field(True), Field(False, "no")
    a = Answers(console="switch1")
    assert form.ready(a, ok, ok)
    assert not form.ready(a, no, ok)
    assert not form.ready(Answers(), ok, ok)
    assert not form.ready(a, ok, no)
    assert not form.ready(Answers(console="switch1", languages=("fr",)), ok, ok)


# ---- the command line -----------------------------------------------------------------------------------------
G, O, W = "the game", "the out", "the work"


def test_argv_is_the_command_line():
    same = Answers(ff7=G, console="switch1", target="ftp", ftp="192.0.2.20:5000", languages=("en", "de"))
    assert form.argv(same, O, W) == [
        "--console", "switch1", "--ff7", G, "--out", O, "--work", W, "--languages", "en,de",
        "--ftp", "192.0.2.20:5000", "--progress"]
    assert form.argv(same, O, W, send_only=True) == [
        "--push-only", "--console", "switch1", "--out", O, "--ftp", "192.0.2.20:5000", "--progress"]


@pytest.mark.parametrize("console, out, work", [("switch1", "out-switch1", "work-switch1"),
                                                ("switch2", "out", "work")])
def test_argv_of_02s_answers(tmp_path, console, out, work):
    """The options and folders 0.2.2 built with, so that finished work is found again."""
    (tmp_path / "card").mkdir()
    saved = {"console": console, "ff7": str(tmp_path), "target": "sd", "sd": str(tmp_path / "card"),
             "languages": "en,fr"}
    dd = str(tmp_path / "dd")
    a = form.first_answers(saved, [])
    built = form.argv(a, *settings.folders(dd, a.console))
    assert built == ["--console", console, "--ff7", str(tmp_path), "--out", os.path.join(dd, out),
                     "--work", os.path.join(dd, work), "--languages", "en,fr", "--sd", str(tmp_path / "card"),
                     "--progress"]


def test_argv_is_taken_by_the_builder(tmp_path):
    a = Answers(ff7=str(tmp_path), console="switch1", sd=str(tmp_path), languages=("en", "de"))
    out, work = str(tmp_path / "out"), str(tmp_path / "work")
    got = ff7nx_build.parse_args(form.argv(a, out, work) + ["--kit", "k"], {})
    assert (got.console, got.ff7, got.out, got.work, got.sd, got.languages) == (
        "switch1", a.ff7, out, work, a.sd, ("en", "de"))
    got = ff7nx_build.parse_args(form.argv(a, out, work, send_only=True), {})
    assert got.push_only and got.sd == a.sd


@pytest.mark.parametrize("typed", ["{}", '  "{}"  ', "'{}' "])
def test_any_path(tmp_path, typed):
    g = game(tmp_path / "Jeux d'été 日本 (x)")
    card_dir = tmp_path / "Carte d'été 日本"
    card_dir.mkdir()
    a = Answers(ff7=typed.format(g), console="switch1", sd=typed.format(card_dir))
    assert form.check_game(a.ff7, []) == Field(True, "✓ This is the right version")
    assert form.check_target(a, str(tmp_path / "out")).ok
    built = form.argv(a, O, W)
    assert built[built.index("--ff7") + 1] == g
    assert built[built.index("--sd") + 1] == str(card_dir)


def test_typed_home(tmp_path, monkeypatch):
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("USERPROFILE", str(tmp_path))
    if os.name == "nt":
        pytest.skip("~ is not expanded on Windows")
    g = game(tmp_path / "FF7")
    assert form.check_game("~/FF7", []).ok
    assert form.argv(Answers(ff7="~/FF7", console="switch1"), O, W)[3] == g


def test_a_folder_that_exists_is_taken_as_it_is(tmp_path):
    folder = tmp_path / "card "
    folder.mkdir()
    built = form.argv(Answers(console="switch1", sd=str(folder)), O, W, send_only=True)
    assert built[built.index("--sd") + 1] == str(folder)


def test_a_nul_in_a_field_raises_nothing(tmp_path):
    """A pasted text can hold one; the system calls refuse it with a ValueError."""
    assert not form.check_game("a\0b", []).ok
    assert not form.check_target(Answers(sd="a\0b"), str(tmp_path)).ok
