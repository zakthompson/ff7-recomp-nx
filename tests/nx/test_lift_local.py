"""tools/lift_local.sh: refuses to run without FFNx manifests (an unmatched glob would reach the lifter as a name).

The script runs from a copy in a fake repo root (tools/lift_local.sh, env.sh, caps.sh), so nothing of this checkout
is read or written; it must stop before it imports the install."""
import os
import shutil
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def test_no_manifests_refused(tmp_path):
    tools = tmp_path / "root" / "tools"
    tools.mkdir(parents=True)
    for f in ("lift_local.sh", "env.sh", "caps.sh"):
        shutil.copy(os.path.join(ROOT, "tools", f), tools / f)
    (tmp_path / "root" / "config" / "ffnx_manifests").mkdir(parents=True)
    r = subprocess.run(["bash", str(tools / "lift_local.sh"), str(tmp_path / "no-install")], capture_output=True,
                       text=True, cwd=tmp_path)
    assert r.returncode == 1, r.stdout + r.stderr
    assert "error: no FFNx manifests (config/ffnx_manifests/*.json)" in r.stderr, r.stderr
    assert "import_game" not in r.stdout + r.stderr
