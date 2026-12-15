"""The fake tools themselves (conftest.fake_tool): a canary for the Windows launcher form (distlib's t64.exe, a #!python
line and a zipped __main__.py) and the POSIX #!/bin/sh form. If the launcher cannot start or mangles arguments, this
fails first, with a plain message, before the builder tests that run fake LLVMs and pythons fail obscurely."""
import json
import os
import subprocess
import sys

from conftest import EXE, fake_ld, fake_python, fake_tool

ARGS = ["plain", "a b", 'q"uote', "it's", "José → é", "back\\slash\\", ""]


def test_fake_tool_passes_argv_and_exit_code(tmp_path):
    p = fake_tool(tmp_path / "dir with space" / "echo",
                  "import json, sys\nprint(json.dumps(sys.argv[1:]))\nsys.exit(7)\n")
    assert p == str(tmp_path / "dir with space" / "echo") + EXE
    r = subprocess.run([p] + ARGS, capture_output=True, text=True, encoding="utf-8")
    assert r.returncode == 7, r.stderr
    assert json.loads(r.stdout) == ARGS


def test_fake_ld_and_python(tmp_path):
    ld = fake_ld(tmp_path / "ld.lld", 3, "ld.lld: error: broken")
    r = subprocess.run([ld, "--version"], capture_output=True, text=True)
    assert (r.returncode, r.stdout.strip()) == (0, "LLD 23.1.5 (compatible with GNU linkers)")
    r = subprocess.run([ld, "-r", "x.o"], capture_output=True, text=True)
    assert (r.returncode, r.stdout.strip()) == (3, "ld.lld: error: broken")
    py = fake_python(tmp_path / "bare-python")
    r = subprocess.run([py, "-c", "import sys; print(sys.flags.no_site, sys.executable == %r)" % sys.executable],
                       capture_output=True, text=True)
    assert (r.returncode, r.stdout.split()) == (0, ["1", "True"]), r.stderr
    assert os.path.isfile(py)
