"""builder/ff7nx/stage.py: the owned (sd/) and seed-only (sd-seed/) split, on a fake install (no game bytes)."""
import os

import pytest

from conftest import FAKE_EXE, write
from ff7nx import check, consoles, sdcopy, stage

TEMPLATE = b"renderer_backend = 0\ntrace_music = false\ntrace_sfx = false\ngame_language = 0\n"
SEED = ["boosters.txt", "game/FFNx.toml", "game/ff7input.cfg", "game/lighting/config.toml"]
SEED_ROOT = "ff7-recomp-nx/"


@pytest.fixture
def src(steam_install, tmp_path):
    for lang in ("en", "fr", "de", "es", "ja"):
        write(str(steam_install / "ff7" / "workingdir" / "data" / f"lang-{lang}" / "kernel" / "kernel.bin"), b"k")
    write(str(steam_install / "ff7" / "workingdir" / "data" / "lang-en" / "kernel" / "KERNEL.BIN"), b"kernel")
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    shaders = tmp_path / "shaders"
    write(str(shaders / "FFNx.flat.vk.frag"), b"FSH")
    misc = tmp_path / "misc"
    write(str(misc / "FFNx.toml"), TEMPLATE)
    write(str(misc / "FFNx.music.toml"), b"# music\n")
    write(str(misc / "FFNx.lighting.toml"), b"shadowmap_resolution = 2048\n")
    nro = tmp_path / "game.nro"
    write(str(nro), b"NRO0")
    var = tmp_path / "7thHeaven.var"
    write(str(var), b"var bytes\n")
    return stage.StageSources(check.check_install(str(steam_install)), str(nro), str(shaders), str(misc), str(var))


def files_under(d):
    return sorted(os.path.relpath(os.path.join(dp, n), d).replace(os.sep, "/")
                  for dp, _, ns in os.walk(d) for n in ns)


def go(src, tmp_path, **kw):
    out = tmp_path / "out"
    stage.stage_sd(src, str(out), **kw)
    return out


def test_seed_split(src, tmp_path):
    out = go(src, tmp_path)
    assert files_under(out / "sd-seed" / "ff7-recomp-nx") == SEED
    owned = files_under(out / "sd")
    for s in SEED:
        assert SEED_ROOT + s not in owned
    assert "ff7-recomp-nx/mods/profile.xml" not in owned


def test_seed_split_test_mods(src, tmp_path):
    out = go(src, tmp_path, test_mods=True)
    assert files_under(out / "sd-seed" / "ff7-recomp-nx") == sorted(SEED + ["mods/profile.xml"])
    assert "ff7-recomp-nx/mods/profile.xml" not in files_under(out / "sd")
    assert (out / "sd" / "ff7-recomp-nx" / "mods" / "HextTest" / "mod.xml").is_file()


def test_template_is_pristine(src, tmp_path):
    out = go(src, tmp_path)
    t = (out / "sd" / "ff7-recomp-nx" / "game" / "FFNx.template.toml").read_bytes()
    assert t == TEMPLATE
    assert (out / "sd-seed" / "ff7-recomp-nx" / "game" / "FFNx.toml").read_bytes() != TEMPLATE


def test_shipped_ffnx_toml_has_no_dev_traces(src, tmp_path):
    toml = lambda o: (o / "sd-seed" / "ff7-recomp-nx" / "game" / "FFNx.toml").read_text()
    assert "trace_music = true" not in toml(go(src, tmp_path))
    dev = toml(go(src, tmp_path / "dev", dev=True))
    assert "trace_music = true" in dev and "trace_sfx = true" in dev


def test_7thheaven_var_staged(src, tmp_path):
    out = go(src, tmp_path)
    assert (out / "sd" / "ff7-recomp-nx" / "mods" / "7thHeaven.var").read_bytes() == b"var bytes\n"


def test_languages(src, tmp_path):
    data = lambda o: sorted(os.listdir(o / "sd" / "ff7-recomp-nx" / "game" / "data"))
    d = data(go(src, tmp_path))
    assert [x for x in d if x.startswith("lang-")] == ["lang-de", "lang-en", "lang-es", "lang-fr"]
    d = data(go(src, tmp_path / "en", languages=("en",)))
    assert [x for x in d if x.startswith("lang-")] == ["lang-en"]


def test_hardlinks_same_volume(src, tmp_path):
    out = go(src, tmp_path)
    staged = out / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe"
    assert staged.read_bytes() == FAKE_EXE
    assert os.stat(staged).st_ino == os.stat(src.install.exe).st_ino


def test_copy_said_once_when_linking_fails(src, tmp_path, monkeypatch, capsys):
    def nolink(*a, **k):
        raise OSError(18, "Invalid cross-device link")
    monkeypatch.setattr(os, "link", nolink)
    out = go(src, tmp_path)
    assert (out / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe").read_bytes() == FAKE_EXE
    out = capsys.readouterr().out
    assert out.count("stage: copying (the files can't be linked there)") == 1
    assert "another volume" not in out   # the reason is not always another volume (EACCES, EINVAL, FAT/exFAT)


@pytest.mark.parametrize("test_mods", [False, True])
def test_stale_seed_files_removed_from_sd(src, tmp_path, test_mods, capsys):
    """Seed files an older staging left under sd/ would be pushed owned and overwrite the card's: they are removed."""
    sd_root = tmp_path / "out" / "sd" / "ff7-recomp-nx"
    stale = [sd_root / p for p in ("game/FFNx.toml", "boosters.txt", "game/ff7input.cfg", "game/lighting/config.toml",
                                    "mods/profile.xml")]
    for p in stale:
        write(str(p), b"old")
    go(src, tmp_path, test_mods=test_mods)
    for p in stale:
        assert not p.exists(), p
    out = capsys.readouterr().out
    assert f"stage: removed {stale[0]} from sd/ (seed-only now: sd-seed/)" in out
    assert (tmp_path / "out" / "sd-seed" / "ff7-recomp-nx" / "boosters.txt").read_bytes() != b"old"


def test_the_buttons_set_in_the_game_are_kept(src, tmp_path):
    """The game writes ff7input.cfg itself when the player changes the buttons in its menu. Up to 0.2.2 it was staged
    under sd/, so that each copy put the PC's back: the next build in such an out folder drops it from there."""
    name = os.path.join("ff7-recomp-nx", "game", "ff7input.cfg")
    out, card = go(src, tmp_path, kit_version="0.2.2"), tmp_path / "card"
    os.rename(out / "sd-seed" / name, out / "sd" / name)   # as 0.2.2 left it: staged whole, and copied
    card.mkdir()
    copy = lambda reseed=False: sdcopy.install_to(str(out), str(card), reseed, log=lambda m: None)   # noqa: E731
    copy()
    assert (card / name).read_bytes() == b"cfg" and stage.read_marker(str(out))["kit"] == "0.2.2"
    (card / name).write_bytes(b"the player's")

    go(src, tmp_path, kit_version="0.3.0")
    assert not (out / "sd" / name).exists() and (out / "sd-seed" / name).read_bytes() == b"cfg"
    copy()
    assert (card / name).read_bytes() == b"the player's"
    assert open(src.install.cfg, "rb").read() == b"cfg"
    copy(reseed=True)
    assert (card / name).read_bytes() == b"cfg"
    (card / name).unlink()   # a card without one gets the PC's
    copy()
    assert (card / name).read_bytes() == b"cfg"


def test_copy_forces_copies(src, tmp_path, capsys):
    out = go(src, tmp_path, copy=True)
    staged = out / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe"
    assert staged.read_bytes() == FAKE_EXE
    assert os.stat(staged).st_ino != os.stat(src.install.exe).st_ino
    assert capsys.readouterr().out.count("stage: copying (--copy)") == 1


def test_copy_converts_hard_linked_staging(src, tmp_path, capsys):
    """--copy over a staging folder an earlier run hard-linked: each link to the install becomes a copy (logged)."""
    out = go(src, tmp_path)
    staged = out / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe"
    assert os.stat(staged).st_ino == os.stat(src.install.exe).st_ino
    capsys.readouterr()
    go(src, tmp_path, copy=True)
    assert staged.read_bytes() == FAKE_EXE
    assert os.stat(staged).st_ino != os.stat(src.install.exe).st_ino
    log = capsys.readouterr().out
    assert log.count("stage: --copy: a staged file was a hard link to the install: replaced by a copy (so is every "
                     "other)") == 1, log
    # a third run with --copy: the copies stand (unchanged), nothing is converted again
    go(src, tmp_path, copy=True)
    assert "a hard link to the install" not in capsys.readouterr().out


LAUNCHER_OWNED = ("ff7-recomp-nx/config/launcher.json", "ff7-recomp-nx/catalogs", "ff7-recomp-nx/profiles",
                  "ff7-recomp-nx/downloads")


@pytest.mark.parametrize("test_mods", [False, True])
def test_launcher_files_never_staged(src, tmp_path, test_mods):
    """Design 4's anti-goal: the builder never writes the launcher's own files (its settings, catalogs, profiles and
    downloads are the player's, made on the console); neither sd/ nor sd-seed/ holds them, so a push never touches them."""
    out = go(src, tmp_path, test_mods=test_mods)
    for top in ("sd", "sd-seed"):
        for rel in LAUNCHER_OWNED:
            assert not (out / top / rel).exists(), f"{top}/{rel}"
        staged = files_under(out / top)
        for rel in LAUNCHER_OWNED:
            assert not [f for f in staged if f == rel or f.startswith(rel + "/")], (top, rel)


def test_marker_written_last_outside_the_card(src, tmp_path):
    out = go(src, tmp_path, kit_version="v1.2.3")
    m = stage.read_marker(str(out))
    assert m["kit"] == "v1.2.3" and m["staged"]
    assert ".staged" not in files_under(out / "sd") + files_under(out / "sd-seed")
    assert not any(n.endswith(".staged") for n in files_under(out / "sd") + files_under(out / "sd-seed"))


def test_staged_marker_names_console(src, tmp_path):
    """S1b Task 7: .staged gains `console: <key>` (the console the card was staged for); the default is switch2."""
    out = go(src, tmp_path, kit_version="v1")
    assert stage.read_marker(str(out))["console"] == "switch2"
    write(os.path.join(src.shaders, "FFNx.flat.gles.frag"), b"GLES")
    stage.stage_sd(src, str(out), console="switch1", kit_version="v1")
    m = stage.read_marker(str(out))
    assert m["console"] == "switch1" and m["kit"] == "v1"
    assert (out / ".staged").read_text().splitlines()[:2] == ["kit: v1", "console: switch1"]


def test_interrupted_stage_leaves_no_marker(src, tmp_path):
    out = go(src, tmp_path)
    assert stage.read_marker(str(out))
    src.nro = str(tmp_path / "gone.nro")   # the next stage fails before it finishes
    with pytest.raises(stage.StageError):
        stage.stage_sd(src, str(out))
    assert stage.read_marker(str(out)) is None


@pytest.mark.parametrize("code", [22, 13])   # EINVAL, EACCES
def test_stage_link_falls_back_on_any_oserror(src, tmp_path, monkeypatch, capsys, code):
    def nolink(*a, **k):
        raise OSError(code, "no links here")
    monkeypatch.setattr(os, "link", nolink)
    out = go(src, tmp_path)
    assert (out / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe").read_bytes() == FAKE_EXE
    out = capsys.readouterr().out
    assert out.count("stage: copying (the files can't be linked there)") == 1
    assert "another volume" not in out   # the reason is not always another volume (EACCES, EINVAL, FAT/exFAT)


def test_consoles_table():
    assert consoles.get("switch1").shader_tag == ".gles."
    assert consoles.get("switch2").title == "Switch 2"
    assert consoles.KEYS == ("switch1", "switch2") and consoles.DEFAULT == "switch2"
    with pytest.raises(ValueError, match=r"unknown console 'switch3' \(known: switch1, switch2\)"):
        consoles.get("switch3")


def test_dev_build_takes_the_default_launcher():
    """S1b Task 3: both consoles' game NRO builds borealis by default; FF7NX_LAUNCHER=stub is a control, not the build
    stage_sd's hint names."""
    for key in consoles.KEYS:
        assert consoles.get(key).dev_build == f"bash tools/nx/build_{key}.sh --game"


def test_switch1_overrides_are_known_keys():
    """A Switch 1 override whose key is not in FFNX_OVERRIDES would be silently dropped."""
    assert set(stage.FFNX_OVERRIDES_SWITCH1) <= {k for k, _ in stage.FFNX_OVERRIDES}


@pytest.mark.parametrize("how", ["link", "copy", "no 7thHeaven.var", "test mods"])
def test_progress_in_bytes(how, src, tmp_path):
    """The total is known before the first file; a file counts when it is there, linked, copied or left as it was."""
    out, seen = tmp_path / "out", []
    if how == "no 7thHeaven.var":
        os.remove(src.var7h)

    def progress(done, total):
        if not seen:
            assert not (out / "sd").exists()
        seen.append((done, total))

    for _ in range(2):   # the second time every file is there
        seen.clear()
        go(src, tmp_path, copy=how == "copy", test_mods=how == "test mods",
           on_progress=progress if not out.exists() else lambda *a: seen.append(a))
        total = seen[0][1]
        assert seen[0] == (0, total) and seen[-1] == (total, total) and seen == sorted(seen) and len(seen) > 10
        if how != "test mods":
            files = [os.path.join(dp, n) for dp, _, ns in os.walk(out / "sd") for n in ns] + [src.install.cfg]
            assert total == sum(map(os.path.getsize, files)) and len(seen) == len(files) + 1
