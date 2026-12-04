"""tools/nx/kit_icon.sh: the kit's NRO icon from docs/images/icon.svg (sips), refused without it unless
FF7NX_KIT_DEFAULT_ICON=1 ships libounce's default icon (logged)."""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "kit_icon.sh")


def run(svg, out, **env):
    e = dict(os.environ)
    e.pop("FF7NX_KIT_DEFAULT_ICON", None)
    e.update(env)
    return subprocess.run(["bash", TOOL, str(svg), str(out)], capture_output=True, text=True, env=e)


def test_no_svg_refused(tmp_path):
    r = run(tmp_path / "none.svg", tmp_path / "icon.jpg")
    assert r.returncode == 1, r.stdout + r.stderr
    assert f"error: kit_icon: no {tmp_path / 'none.svg'}: the kit's icon cannot be made" in r.stderr
    assert "FF7NX_KIT_DEFAULT_ICON=1" in r.stderr
    assert not (tmp_path / "icon.jpg").exists()


def test_default_icon_with_toggle(tmp_path):
    dkp = tmp_path / "dkp"
    (dkp / "libounce").mkdir(parents=True)
    (dkp / "libounce" / "default_icon.jpg").write_bytes(b"\xff\xd8default")
    r = run(tmp_path / "none.svg", tmp_path / "icon.jpg", FF7NX_KIT_DEFAULT_ICON="1", DEVKITPRO=str(dkp))
    assert r.returncode == 0, r.stdout + r.stderr
    assert (tmp_path / "icon.jpg").read_bytes() == b"\xff\xd8default"
    assert "FF7NX_KIT_DEFAULT_ICON=1, so the kit carries libounce's default icon" in r.stdout
    r = run(tmp_path / "none.svg", tmp_path / "icon2.jpg", FF7NX_KIT_DEFAULT_ICON="1", DEVKITPRO=str(tmp_path / "x"))
    assert r.returncode == 1 and "default_icon.jpg is missing" in r.stderr, r.stdout + r.stderr


@pytest.mark.skipif(shutil.which("sips") is None, reason="no sips (macOS only)")
def test_icon_from_svg(tmp_path):
    r = run(os.path.join(ROOT, "docs", "images", "icon.svg"), tmp_path / "icon.jpg")
    assert r.returncode == 0, r.stdout + r.stderr
    assert (tmp_path / "icon.jpg").read_bytes()[:2] == b"\xff\xd8"
    assert r.stdout.startswith("kit_icon: ")
