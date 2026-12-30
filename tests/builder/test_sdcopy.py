"""builder/ff7nx/sdcopy.py: out/sd and out/sd-seed copied to a folder (an SD card's root) with ftp.push's rules."""
import errno
import json
import os

import pytest

from conftest import write
from ff7nx import ftp, sdcopy


@pytest.fixture
def out(tmp_path):
    o = tmp_path / "out"
    write(str(o / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"), b"NRO0")
    write(str(o / "sd" / "ff7-recomp-nx" / "game" / "data" / "field" / "flevel.lgp"), b"lgp")
    write(str(o / "sd-seed" / "ff7-recomp-nx" / "game" / "FFNx.toml"), b"builder's toml")
    write(str(o / "sd-seed" / "ff7-recomp-nx" / "boosters.txt"), b"speed=1\n")
    return o


def rd(p):
    return p.read_bytes()


def test_sd_copy_keeps_seed_files(out, tmp_path):
    card = tmp_path / "card"
    write(str(card / "ff7-recomp-nx" / "game" / "FFNx.toml"), b"the player's toml")
    write(str(card / "Nintendo" / "other.bin"), b"not ours")
    said = []
    rep = sdcopy.install_to(str(out), str(card), reseed=False, log=said.append)
    assert (rep.uploaded, rep.skipped, rep.kept) == (3, 0, 1)
    assert rd(card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro") == b"NRO0"
    assert rd(card / "ff7-recomp-nx" / "game" / "data" / "field" / "flevel.lgp") == b"lgp"
    assert rd(card / "ff7-recomp-nx" / "game" / "FFNx.toml") == b"the player's toml"   # seed: kept
    assert rd(card / "ff7-recomp-nx" / "boosters.txt") == b"speed=1\n"                  # seed: absent, written
    assert rd(card / "Nintendo" / "other.bin") == b"not ours"
    assert any("kept /ff7-recomp-nx/game/FFNx.toml" in s for s in said)
    assert not [p for p in card.rglob("*") if p.name.endswith(".part")]

    # again: nothing to copy (the same content, by ftp.push's .pushed.json hashes; both seed files now on the card)
    rep = sdcopy.install_to(str(out), str(card), reseed=False, log=said.append)
    assert (rep.uploaded, rep.skipped, rep.kept) == (0, 2, 2)
    keys = list(json.loads((out / ".pushed.json").read_text()))
    assert keys == ["card:" + (card / "ff7-recomp-nx" / "card-id.txt").read_text().strip()]

    # a changed file of the same size is copied again; the card's own copy of a seed file still kept
    write(str(out / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"), b"NRO1")
    rep = sdcopy.install_to(str(out), str(card), reseed=False, log=said.append)
    assert (rep.uploaded, rep.skipped, rep.kept) == (1, 1, 2)
    assert rd(card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro") == b"NRO1"

    # --reseed: the seed files are overwritten
    rep = sdcopy.install_to(str(out), str(card), reseed=True, log=said.append)
    assert (rep.uploaded, rep.skipped, rep.kept) == (2, 2, 0)
    assert rd(card / "ff7-recomp-nx" / "game" / "FFNx.toml") == b"builder's toml"


def test_sd_copy_refuses_dest_inside_out(out, tmp_path):
    for dest in (out, out / "sd", out / "sd-seed" / "ff7-recomp-nx"):
        dest.mkdir(parents=True, exist_ok=True)
        with pytest.raises(sdcopy.SdCopyError) as e:
            sdcopy.install_to(str(out), str(dest), reseed=False, log=lambda m: None)
        assert "inside" in str(e.value)
    # the same folder spelled another way (a trailing separator, a ..)
    with pytest.raises(sdcopy.SdCopyError):
        sdcopy.install_to(str(out), str(out / "sd") + os.sep, reseed=False, log=lambda m: None)
    with pytest.raises(sdcopy.SdCopyError):
        sdcopy.install_to(str(out), str(out / "x" / ".." / "sd"), reseed=False, log=lambda m: None)
    # a sibling whose name starts with out's is not inside it
    sib = tmp_path / "out-card"
    sib.mkdir()
    assert sdcopy.install_to(str(out), str(sib), reseed=False, log=lambda m: None).uploaded == 4


def test_sd_copy_refuses_a_missing_folder(out, tmp_path):
    with pytest.raises(sdcopy.SdCopyError) as e:
        sdcopy.install_to(str(out), str(tmp_path / "unplugged"), reseed=False, log=lambda m: None)
    assert "is the SD card in" in str(e.value)
    assert not (tmp_path / "unplugged").exists()


def test_sd_copy_needs_a_staged_out(tmp_path):
    card = tmp_path / "card"
    card.mkdir()
    with pytest.raises(sdcopy.SdCopyError):
        sdcopy.install_to(str(tmp_path / "nothing"), str(card), reseed=False, log=lambda m: None)


def test_sd_copy_a_card_without_id_keeps_todays_entries(out, tmp_path):
    card = tmp_path / "card"
    said = []
    card.mkdir()
    sdcopy.install_to(str(out), str(card), reseed=False, log=said.append)
    entries = json.loads((out / ".pushed.json").read_text()).popitem()[1]
    (card / "ff7-recomp-nx" / "card-id.txt").unlink()   # as 0.2.2 left the card and the build's folder
    (out / ".pushed.json").write_text(json.dumps({"folder:" + sdcopy._key(str(card)): entries}))
    rep = sdcopy.install_to(str(out), str(card), reseed=False, log=said.append)
    assert (rep.uploaded, rep.skipped, rep.kept) == (0, 2, 2)
    ident = (card / "ff7-recomp-nx" / "card-id.txt").read_text().strip()
    assert json.loads((out / ".pushed.json").read_text()) == {"card:" + ident: entries}


def test_sd_copy_two_cards_in_turn(out, tmp_path):
    """Two cards that show up as the same folder, in turn: each is known by its own id."""
    card = tmp_path / "card"
    card.mkdir()
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 4
    card.rename(tmp_path / "first")
    card.mkdir()
    write(str(card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"), b"OLD0")   # the same size
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 4
    card.rename(tmp_path / "second")
    (tmp_path / "first").rename(card)
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 0


def test_only_the_newest_cards_are_remembered(out, tmp_path):
    """.pushed.json is written again for each file, so it doesn't keep every card there ever was."""
    cards = [tmp_path / f"card {n}" for n in range(ftp.MAX_CARDS + 1)]

    def go(card):
        card.mkdir(exist_ok=True)
        rep = sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None)
        known = json.loads((out / ".pushed.json").read_text())
        assert len(known) <= ftp.MAX_CARDS
        assert "card:" + (card / "ff7-recomp-nx" / "card-id.txt").read_text().strip() in known
        return rep.uploaded

    assert [go(c) for c in cards[:-1]] == [4] * ftp.MAX_CARDS
    assert go(cards[0]) == 0          # used again, with nothing to send: now it is the newest
    assert go(cards[-1]) == 4         # one more than are kept
    assert go(cards[0]) == go(cards[2]) == 0
    assert go(cards[1]) == 2          # the oldest is forgotten: all is sent, but for the player's settings


def test_the_card_in_use_is_not_forgotten(out, tmp_path):
    """Up to now the ids were sorted by name, and there was no bound: the first may be the one that is in use."""
    card = tmp_path / "card"
    card.mkdir()
    sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None)
    ((mine, entries),) = json.loads((out / ".pushed.json").read_text()).items()
    others = {f"card:{n:032x}": {} for n in range(3 * ftp.MAX_CARDS)}
    (out / ".pushed.json").write_text(json.dumps({mine: entries, **others}))
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 0
    known = json.loads((out / ".pushed.json").read_text())
    assert known[mine] == entries and list(known) == [*list(others)[1 - ftp.MAX_CARDS:], mine]


def test_sd_copy_failed_file_leaves_nothing(out, tmp_path):
    """A copy that fails half way removes its .part; the old file stays; the error names the file."""
    card = tmp_path / "card"
    card.mkdir()
    write(str(out / "sd" / "big.bin"), b"1" * (3 << 20))
    sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None)
    write(str(out / "sd" / "big.bin"), b"2" * (3 << 20))
    seen = []

    def full(done, total):
        seen.append(done)
        if done:
            raise OSError(28, "No space left on device")

    with pytest.raises(OSError) as e:
        sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None, on_progress=full)
    assert (e.value.errno, e.value.filename) == (28, str(out / "sd" / "big.bin"))
    assert 0 < seen[-1] < 3 << 20   # inside big.bin, the first file
    assert rd(card / "big.bin") == b"1" * (3 << 20)
    assert not [p for p in card.rglob("*") if p.name.endswith(".part")]


def test_a_file_is_on_the_card_before_it_is_called_sent(out, tmp_path, monkeypatch):
    """A card pulled without ejecting must not hold a file of the right name and size whose contents never arrived:
    every later copy would skip it."""
    card, flushed, real = tmp_path / "card", {}, os.fsync
    card.mkdir()

    def fsync(fd):
        (part,) = card.rglob("*.part")
        name = part.with_suffix("")
        record = out / ".pushed.json"
        assert not name.exists() and not (record.exists() and name.name in record.read_text())
        real(fd)
        flushed[name] = os.fstat(fd).st_size

    monkeypatch.setattr(os, "fsync", fsync)
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 4
    assert flushed == {p: p.stat().st_size for p in card.rglob("*") if p.is_file()}
    assert card / "ff7-recomp-nx" / "card-id.txt" in flushed and len(flushed) == 5


@pytest.mark.parametrize("code", ["EINVAL", "ENOTSUP", "EOPNOTSUPP", "ENOSYS", "EBADF"])
def test_a_drive_that_cannot_flush_is_copied_to(out, tmp_path, monkeypatch, code):
    card, asked = tmp_path / "card", []
    card.mkdir()

    def fsync(fd):
        asked.append(fd)
        raise OSError(getattr(errno, code), "no such thing here")

    monkeypatch.setattr(os, "fsync", fsync)
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 4
    assert len(asked) == 5 and rd(card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro") == b"NRO0"
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 0


def test_a_flush_that_fails_is_a_failed_copy(out, tmp_path, monkeypatch):
    card, nro = tmp_path / "card", out / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"
    card.mkdir()
    sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None)
    write(str(nro), b"NRO1")

    def fsync(fd):
        raise OSError(errno.EIO, "Input/output error")

    with monkeypatch.context() as m:
        m.setattr(os, "fsync", fsync)
        with pytest.raises(OSError) as e:
            sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None)
    assert (e.value.errno, e.value.filename) == (errno.EIO, str(nro))
    assert rd(card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro") == b"NRO0"
    assert not list(card.rglob("*.part"))
    assert sdcopy.install_to(str(out), str(card), reseed=False, log=lambda m: None).uploaded == 1


def test_sd_copy_progress(out, tmp_path, capsys):
    card = tmp_path / "card"
    write(str(card / "ff7-recomp-nx" / "game" / "FFNx.toml"), b"the player's toml")
    write(str(out / "sd" / "big.bin"), b"1" * (3 << 20))
    total = sum(p.stat().st_size + sdcopy.FolderConn.file_cost
                for d in ("sd", "sd-seed") for p in (out / d).rglob("*") if p.is_file())
    for _ in range(2):
        seen, said = [], []

        def progress(done, of, found=0):
            seen.append((done, of))
            print("progress")   # goes where the caller's prints go, not into the copy's log

        sdcopy.install_to(str(out), str(card), reseed=False, log=said.append, on_progress=progress)
        assert seen[0] == (0, total) and seen[-1] == (total, total) and seen == sorted(seen)
        assert capsys.readouterr().out == "progress\n" * len(seen) and "progress" not in said


# the builder's --sd DIR
import ff7nx_build  # noqa: E402


@pytest.fixture
def install(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return steam_install


def build(kit, ff7, llvm, tmp_path, *extra):
    return ff7nx_build.main(["--kit", str(kit), "--ff7", str(ff7), "--out", str(tmp_path / "out"), "--llvm", str(llvm),
                             *extra], env={})


def test_cli_build_with_sd(install, kit_dir, llvm_dir, tmp_path, capsys):
    card = tmp_path / "card"
    write(str(card / "ff7-recomp-nx" / "game" / "FFNx.toml"), b"the player's toml")
    assert build(kit_dir, install, llvm_dir, tmp_path, "--sd", str(card)) == 0
    out = capsys.readouterr().out
    assert (card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").read_bytes() == \
        (tmp_path / "out" / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").read_bytes()
    assert (card / "ff7-recomp-nx" / "game" / "FFNx.toml").read_bytes() == b"the player's toml"
    assert (card / "ff7-recomp-nx" / "boosters.txt").is_file()
    assert not (card / ".staged").exists() and not (card / "sd").exists()
    assert "[builder] sd: copying " in out and " seed files kept" in out
    assert "ftp: not asked" not in out
    log = (tmp_path / "out" / "builder.log").read_text()
    assert "[builder] sd: " in log


def test_cli_sd_usage(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert build(kit_dir, install, llvm_dir, tmp_path, "--sd", str(tmp_path / "unplugged")) == 64
    assert "is the SD card in" in capsys.readouterr().err
    (tmp_path / "out" / "sd").mkdir(parents=True)
    assert build(kit_dir, install, llvm_dir, tmp_path, "--sd", str(tmp_path / "out" / "sd")) == 64
    assert "inside --out" in capsys.readouterr().err
    assert not (tmp_path / "out" / "builder.log").exists()   # refused before anything was built
    card = tmp_path / "card"
    card.mkdir()
    a = ff7nx_build.parse_args(["--kit", "k", "--ff7", "f", "--sd", str(card), "--reseed"], {})
    assert a.sd == str(card) and a.reseed and a.ftp is None


def test_push_only_with_sd(tmp_path, capsys):
    out = tmp_path / "out"
    write(str(out / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"), b"NRO")
    card = tmp_path / "card"
    card.mkdir()
    assert ff7nx_build.main(["--push-only", "--out", str(out), "--sd", str(card)], env={}) == 1   # not staged
    assert not (card / "switch").exists()
    write(str(out / ".staged"), b"kit: v1\nstaged: t\n")
    assert ff7nx_build.main(["--push-only", "--out", str(out), "--sd", str(card)], env={}) == 0
    assert (card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").read_bytes() == b"NRO"
    assert "sd: 1 copied, 0 unchanged" in capsys.readouterr().out


def test_cli_sd_bare_drive_is_its_root(monkeypatch, capsys):
    """Windows: --sd Q: (that drive's current folder) is taken as Q:\\, the card's root."""
    monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32")
    assert ff7nx_build.main(["--kit", "k", "--ff7", "f", "--sd", "Q:"], env={}) == 64
    assert "--sd Q:\\: no such folder" in capsys.readouterr().err
