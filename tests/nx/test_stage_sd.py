"""tools/nx/stage_sd.py: stage the SD card's files from a fake install (no game bytes), and push them over FTP.

The fake install has the Steam 2026 layout (ff7/resources/ff7_1.02/ff7_en, ff7/workingdir/{data,ff7input.cfg});
the shaders, the NRO and FFNx's misc folder are fakes too, except one test that reads the real FFNx.toml template.
"""
import importlib.util
import os
import sys
import threading
import tomllib

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
_spec = importlib.util.spec_from_file_location("stage_sd", os.path.join(ROOT, "tools", "nx", "stage_sd.py"))
stage_sd = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(stage_sd)

# pyftpdlib's own (push test): an anonymous user with write access (wanted), and its use of utcfromtimestamp
pytestmark = pytest.mark.filterwarnings("ignore:write permissions assigned to anonymous user",
                                        "ignore::DeprecationWarning:pyftpdlib.handlers.ftp.control")

TEMPLATE = """# FFNx's defaults (a cut-down template)
renderer_backend = 0
fullscreen = false
#external_audio_sample_rate = 22050
external_audio_sample_rate = 44100
trace_music = false
trace_sfx = false
show_version = true
show_renderer_backend = true
aspect_ratio = 0
enable_uncrop = false
internal_resolution_scale = 0
ff7_fps_limiter = 1
game_language = 0
"""

# the overrides the stage writes: the Android launcher's (GameInstall.writeFfnxToml with its defaults), then M2's
WANT = {
    "renderer_backend": 5, "fullscreen": True, "ff7_fps_limiter": 3, "speedhack_min": 1.0, "show_fps": False,
    "crt_filter": False, "show_version": False, "show_renderer_backend": False, "enable_steam_achievements": False,
    "trace_achievement": False, "game_language": 1, "aspect_ratio": 2, "enable_uncrop": True,
    "internal_resolution_scale": 2, "external_audio_sample_rate": 48000, "trace_music": True, "trace_sfx": True,
}


def write(path, data=b""):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


@pytest.fixture
def fake(tmp_path):
    inst = tmp_path / "FINAL FANTASY VII"
    write(inst / "ff7" / "resources" / "ff7_1.02" / "ff7_en", b"MZ fake exe")
    write(inst / "ff7" / "resources" / "ff7_1.02" / "ff7_ja", b"MZ fake ja exe")
    wd = inst / "ff7" / "workingdir"
    write(wd / "ff7input.cfg", b"fake input cfg")
    data = wd / "data"
    write(data / "lang-en" / "kernel" / "kernel.bin", b"kernel")
    write(data / "lang-en" / "battle" / "scene.bin", b"scene")
    for lang in ("de", "es", "fr", "ja"):
        write(data / f"lang-{lang}" / "kernel" / "kernel.bin", b"other language")
    write(data / "menu" / "menu_us.lgp", b"menu")
    write(data / "sound" / "audio.dat", b"audio")
    write(data / "field" / "flevel.lgp", b"field")
    write(data / "music_ogg" / "config.toml", b"[x]\n")
    shaders = tmp_path / "shaders"
    for name in ("FFNx.flat.vk.vert", "FFNx.flat.vk.frag", "FFNx.smooth.vk.frag"):
        write(shaders / name, b"VSH" if name.endswith("vert") else b"FSH")
    write(shaders / "FFNx.flat.gles.vert", b"gles")
    misc = tmp_path / "misc"
    write(misc / "FFNx.toml", TEMPLATE.encode())
    write(misc / "FFNx.music.toml", b"# music\n")
    write(misc / "FFNx.lighting.toml", b"shadowmap_resolution = 2048\n")
    write(misc / "FFNx.frag", b"not a table")
    nro = tmp_path / "ff7-recomp-nx.nro"
    write(nro, b"NRO0 fake")
    return {"install": inst, "shaders": shaders, "misc": misc, "nro": nro, "out": tmp_path / "stage"}


def stage(f, **kw):
    args = dict(nro=str(f["nro"]), shaders=str(f["shaders"]), misc=str(f["misc"]))
    args.update(kw)
    return stage_sd.stage(str(f["install"]), str(f["out"]), **args)


def files_under(d):
    return sorted(os.path.relpath(os.path.join(dp, n), d).replace(os.sep, "/")
                  for dp, _, ns in os.walk(d) for n in ns)


def test_stage_layout(fake):
    stage(fake)
    sd = fake["out"] / "sd"
    assert (sd / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").read_bytes() == b"NRO0 fake"
    game = sd / "ff7-recomp-nx" / "game"
    assert (game / "ff7_en.exe").read_bytes() == b"MZ fake exe"
    assert (game / "ff7input.cfg").read_bytes() == b"fake input cfg"
    assert files_under(game / "data") == [
        "field/flevel.lgp", "lang-en/battle/scene.bin", "lang-en/kernel/kernel.bin", "menu/menu_us.lgp",
        "music_ogg/config.toml", "sound/audio.dat"]
    assert files_under(game / "shaders") == ["FFNx.flat.vk.frag", "FFNx.flat.vk.vert", "FFNx.smooth.vk.frag"]
    # FFNx's data tables beside FFNx.toml, and the lighting table where FFNx reads it (as the Android launcher)
    assert (game / "FFNx.music.toml").is_file() and (game / "FFNx.lighting.toml").is_file()
    assert (game / "lighting" / "config.toml").read_bytes() == b"shadowmap_resolution = 2048\n"
    assert not (game / "FFNx.frag").exists()
    # the game's save folder (C:\FF7\save), empty: FFNx changes into it at the menu (the NRO makes it too, since a
    # sync sends files only)
    assert (game / "save").is_dir() and os.listdir(game / "save") == []
    # nothing else at the top of the SD card
    assert sorted(os.listdir(sd)) == ["ff7-recomp-nx", "switch"]
    assert sorted(os.listdir(sd / "ff7-recomp-nx")) == ["achievements", "boosters.txt", "game", "mods", "savestates"]


def test_m3_dirs_created(fake):
    """M3-R1: mods/, savestates/ and achievements/ beside game/ (empty: a sync sends files only, the NRO makes them
    too), and boosters.txt beside game/, not inside it."""
    stage(fake)
    root = fake["out"] / "sd" / "ff7-recomp-nx"
    for d in ("mods", "savestates", "achievements"):
        assert (root / d).is_dir() and os.listdir(root / d) == [], d
    assert (root / "boosters.txt").is_file()
    assert not (root / "game" / "boosters.txt").exists()


def test_test_mods_generated(fake):
    """--test-mods: mods/profile.xml, DataTest (a copy of the install's KERNEL.BIN, found whatever its case) and
    HextTest (the engine map's 6.5 contents). Without the flag the mods folder stays empty."""
    stage(fake)
    assert os.listdir(fake["out"] / "sd" / "ff7-recomp-nx" / "mods") == []
    stage(fake, test_mods=True)
    mods = fake["out"] / "sd" / "ff7-recomp-nx" / "mods"
    assert files_under(mods) == [
        "DataTest/data/lang-en/kernel/KERNEL.BIN", "DataTest/mod.xml", "HextTest/hext/save_anywhere.hext",
        "HextTest/hext/save_anywhere_late.hext", "HextTest/mod.xml", "profile.xml"]
    assert (mods / "DataTest" / "data" / "lang-en" / "kernel" / "KERNEL.BIN").read_bytes() == b"kernel"
    assert (mods / "profile.xml").read_text() == '<Profile Language="en"><Mod Path="HextTest"/><Mod Path="DataTest"/></Profile>\n'
    assert (mods / "HextTest" / "hext" / "save_anywhere.hext").read_text() == "M3 hext test: unlock Save in the menu\n6CA3F9 = F9\n"
    assert (mods / "HextTest" / "hext" / "save_anywhere_late.hext").read_text().startswith("Delay=3000\n")
    assert "<Name>M3 data test</Name>" in (mods / "DataTest" / "mod.xml").read_text()
    # a profile the player wrote is kept by a restage
    (mods / "profile.xml").write_text("<Profile/>")
    stage(fake, test_mods=True)
    assert (mods / "profile.xml").read_text() == "<Profile/>"
    # no KERNEL.BIN in the install: said, not skipped
    (fake["install"] / "ff7" / "workingdir" / "data" / "lang-en" / "kernel" / "kernel.bin").unlink()
    with pytest.raises(stage_sd.StageError, match="KERNEL.BIN"):
        stage(fake, test_mods=True)


def test_boosters_not_overwritten(fake):
    """A boosters.txt already staged (the player's own) is kept by a restage."""
    stage(fake)
    b = fake["out"] / "sd" / "ff7-recomp-nx" / "boosters.txt"
    b.write_bytes(b"speed=3\n")
    stage(fake)
    assert b.read_bytes() == b"speed=3\n"


def test_ffnx_toml_overrides(fake):
    stage(fake)
    text = (fake["out"] / "sd" / "ff7-recomp-nx" / "game" / "FFNx.toml").read_text()
    toml = tomllib.loads(text)
    for k, v in WANT.items():
        assert toml[k] == v, k
    # a key is replaced where the template has it (uncommented), not appended a second time
    assert text.count("external_audio_sample_rate = 48000") == 1
    assert "#external_audio_sample_rate = 22050" in text
    assert text.index("renderer_backend = 5") < text.index("fullscreen = true")


def test_ffnx_toml_real_template(fake):
    template = os.path.join(ROOT, "external", "FFNx", "misc", "FFNx.toml")
    if not os.path.isfile(template):
        pytest.skip("external/FFNx not set up (tools/setup.sh)")
    stage(fake, misc=os.path.dirname(template), shaders=str(fake["shaders"]))
    toml = tomllib.loads((fake["out"] / "sd" / "ff7-recomp-nx" / "game" / "FFNx.toml").read_text())
    for k, v in WANT.items():
        assert toml[k] == v, k


def test_restage_is_incremental(fake, capsys):
    stage(fake)
    capsys.readouterr()
    stage(fake)
    out = capsys.readouterr().out
    assert "0 copied" in out
    write(fake["install"] / "ff7" / "workingdir" / "data" / "menu" / "menu_us.lgp", b"menu, changed")
    stage(fake)
    assert "1 copied" in capsys.readouterr().out
    assert (fake["out"] / "sd" / "ff7-recomp-nx" / "game" / "data" / "menu" / "menu_us.lgp").read_bytes() == b"menu, changed"


@pytest.mark.parametrize("missing", [
    "ff7/resources/ff7_1.02/ff7_en", "ff7/workingdir/data", "ff7/workingdir/ff7input.cfg"])
def test_missing_install_piece_fails(fake, missing):
    p = fake["install"] / missing
    if p.is_dir():
        import shutil
        shutil.rmtree(p)
    else:
        p.unlink()
    with pytest.raises(stage_sd.StageError, match=missing.split("/")[-1]):
        stage(fake)


def test_missing_nro_or_shaders_fails(fake, tmp_path):
    with pytest.raises(stage_sd.StageError, match="build_switch2.sh --game"):
        stage(fake, nro=str(tmp_path / "none.nro"))
    with pytest.raises(stage_sd.StageError, match="compile_shaders.sh"):
        stage(fake, shaders=str(tmp_path / "noshaders"))


def test_cli_stage_exit_codes(fake):
    args = ["stage", str(fake["install"]), str(fake["out"]), "--nro", str(fake["nro"]),
            "--shaders", str(fake["shaders"]), "--misc", str(fake["misc"])]
    assert stage_sd.main(args) == 0
    assert stage_sd.main(["stage", str(fake["out"] / "nowhere"), str(fake["out"])]) == 1


# ---- push: ftp.py sync of out/sd to the SD card's root, against a local pyftpdlib server

def test_push_syncs_sd_folder(fake, tmp_path):
    pytest.importorskip("pyftpdlib")
    from pyftpdlib.authorizers import DummyAuthorizer
    from pyftpdlib.handlers import FTPHandler
    from pyftpdlib.servers import FTPServer

    stage(fake)
    root = tmp_path / "sdmc"
    root.mkdir()
    auth = DummyAuthorizer()
    auth.add_anonymous(str(root), perm="elradfmwMT")
    handler = type("Handler", (FTPHandler,), {"authorizer": auth})
    srv = FTPServer(("127.0.0.1", 0), handler)
    stop = threading.Event()

    def run():
        while not stop.is_set():
            srv.serve_forever(timeout=0.05, blocking=False, handle_exit=False)
        srv.close_all()

    t = threading.Thread(target=run, daemon=True)
    t.start()
    try:
        args = ["push", str(fake["out"]), "--host", "127.0.0.1", "--port", str(srv.address[1])]
        assert stage_sd.main(args) == 0
        assert (root / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").read_bytes() == b"NRO0 fake"
        assert (root / "ff7-recomp-nx" / "game" / "data" / "lang-en" / "kernel" / "kernel.bin").read_bytes() == b"kernel"
        assert files_under(root) == files_under(fake["out"] / "sd")
        # nothing staged: push refuses before connecting
        assert stage_sd.main(["push", str(tmp_path / "empty"), "--host", "127.0.0.1",
                              "--port", str(srv.address[1])]) == 1
    finally:
        stop.set()
        t.join(5)


def test_push_defaults_to_the_console():
    ap = stage_sd.build_parser()
    a = ap.parse_args(["push", "out"])
    assert (a.host, a.port) == ("192.168.1.27", 1337)
