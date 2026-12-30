"""The workflows (release.yml, ci.yml) and what they share: the actions .github/actions/freeze and package, and
tools/release/window_check.sh. They run on GitHub only, so their text is checked here, and the steps that decide
something (what is signed, and in which order; what is refused) run here too, taken out of the YAML, with stand-ins for
the programs that need a Mac, a certificate or the network."""
import hashlib
import importlib.util
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import textwrap
import time
import zipfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def _read(*path):
    with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
        return f.read()


YML = _read(".github", "workflows", "release.yml")
CI = _read(".github", "workflows", "ci.yml")
FREEZE = _read(".github", "actions", "freeze", "action.yml")
PACKAGE = _read(".github", "actions", "package", "action.yml")
WINDOW_CHECK = os.path.join(ROOT, "tools", "release", "window_check.sh")
KITS = ("kit-switch1-$V.zip", "kit-switch2-$V.zip")


def job(name, text=YML):
    """The text of one job: from its `  name:` line to the next job's."""
    m = re.search(rf"^  {re.escape(name)}:\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", text, re.S | re.M)
    assert m, f"no job {name}"
    return m.group(1)


def code(text):
    """text without its comments."""
    return re.sub(r"(?m)(^|\s)#.*$", "", text)


def steps(text):
    """The steps of a job or an action, each as its text."""
    text = text.split("steps:\n", 1)[1]
    indent = re.match(r"(?:\s*#.*\n)*( *)- ", text)[1]
    return re.split(rf"(?m)^{indent}- ", code(text))[1:]


def step(text, name):
    """The one step whose name starts so."""
    found = [s for s in steps(text) if re.search(rf"(?m)^\s*name: {re.escape(name)}", s)]
    assert len(found) == 1, (name, len(found))
    return found[0]


def script(text, name):
    """The shell script of the step whose name starts so, as the runner gets it."""
    m = re.search(rf"(?m)^ *(?:- )?name: {re.escape(name)}.*\n(?:(?! *- ).*\n)*? *run: \|\n((?: {{8,}}.*\n|\n)+)", text)
    assert m, f"no script in {name}"
    return textwrap.dedent(m[1])


posix = pytest.mark.skipif(sys.platform == "win32", reason="a step of the macOS or Linux runners")


def bash(tmp_path, text, **env):
    """The script run as GitHub's `shell: bash` does, in tmp_path, which is the runner's temp folder too."""
    return subprocess.run(["bash", "--noprofile", "--norc", "-eo", "pipefail", "-c", text], cwd=tmp_path,
                          env={**os.environ, "RUNNER_TEMP": str(tmp_path), **env}, capture_output=True, text=True)


def test_draft_job_checks_both_kits():
    draft = job("draft")
    for kit in KITS:
        assert f'"{kit}"' in draft, kit
    assert 'grep -qx "$kit" assets.txt' in draft and 'unzip -p "kit/$kit" VERSION' in draft


def test_each_package_job_downloads_both_kits():
    for text in (job("package"), job("macos-sign"), job("package", CI)):
        for kit in KITS:
            assert f'--pattern "{kit}"' in text, kit


def test_each_make_package_line_has_two_kits():
    calls = re.findall(r"make_package\.py --os.*", (PACKAGE + YML + CI).replace("\\\n", " "))
    assert len(calls) == 3, calls   # the packages of Linux and Windows, the macOS app, and its trial
    for c in calls:
        assert c.count("--kit ") == 2, c
        assert all(f"/{kit}" in c for kit in KITS), c


def test_each_package_is_self_tested():
    """The builder for both consoles, and the window on the system's own platform, its lines in the log."""
    for text, platforms in ((PACKAGE, ("windows", "xcb")), (job("macos-sign"), ("cocoa",)),
                            (job("package", CI), ("cocoa",))):
        assert "--self-test --console switch1" in text and "--self-test --console switch2" in text
        for platform in platforms:
            assert re.search(rf'window_check\.sh "\$\w+/ff7-recomp-nx(\.exe)?" {platform}\n', text), platform
    assert "xvfb-run" in PACKAGE and "QT_QPA_PLATFORM=xcb" in PACKAGE
    assert "QT_QPA_PLATFORM" not in code(YML) + code(job("package", CI))   # nothing but the Mac's own there


# ---- what the two workflows share -----------------------------------------------------------------------------------
def test_both_workflows_make_the_package_with_the_same_actions():
    for text in (job("package"), job("package", CI)):
        assert text.index("uses: ./.github/actions/freeze") < text.index("uses: ./.github/actions/package")
        for part in ("pyinstaller", "fetch_llvm.py", 'make_package.py --os "$OS_NAME"', "pip install"):
            assert part not in code(text), part
    for part in ("--require-hashes", "fetch_llvm.py", "pyinstaller --noconfirm", "pe_imports.py"):
        assert part in code(FREEZE), part


def test_release_uses_the_tags_own_copy_of_what_is_shared():
    for name in ("package", "macos-sign"):
        text = job(name)
        assert text.index("ref: refs/tags/${{ inputs.tag }}") < text.index("actions/setup-python" if name != "package"
                                                                           else "./.github/actions/freeze")


def test_no_secret_reaches_shared_code():
    for text in (FREEZE, PACKAGE, _read("tools", "release", "window_check.sh")):
        assert not re.search(r"secrets|github\.token|GH_TOKEN|GITHUB_TOKEN", code(text))
    assert "secrets." not in CI and "pull_request_target" not in CI
    assert re.search(r"(?m)^permissions:\n  contents: read$", CI) and "write" not in code(CI)
    for text in (YML, CI):
        for s in steps_of_all_jobs(text):
            if "GH_TOKEN" in s:
                assert "gh release" in s or "gh api" in s
                assert not re.search(r"\bpython3? |\bpip |\bbash |uses:", s), s
            if "secrets." in s:
                assert not re.search(r"\bpython3? |\bbash |uses:|\bgh ", s), s


def steps_of_all_jobs(text):
    names = re.findall(r"(?m)^  ([a-z-]+):$", text.split("\njobs:\n")[1])
    return [s for name in names for s in steps(job(name, text))]


def test_the_signing_job_runs_nothing_of_others():
    text = code(job("macos-sign"))
    assert not re.search(r"pip |PyInstaller|pyinstaller|fetch_llvm|\./\.github/actions", text)
    assert set(re.findall(r"uses: (\S+)", text)) == {"actions/checkout@v4", "actions/setup-python@v5",
                                                     "actions/download-artifact@v4"}


def test_actions_are_pinned_alike():
    uses = set(re.findall(r"uses: (\S+)", code(YML + CI + FREEZE + PACKAGE)))
    assert uses == {"actions/checkout@v4", "actions/setup-python@v5", "actions/upload-artifact@v4",
                    "actions/download-artifact@v4", "./.github/actions/freeze", "./.github/actions/package"}


# ---- ci.yml ---------------------------------------------------------------------------------------------------------
def test_ci_tests_the_window():
    text = job("tests", CI)
    pins = _read("tools", "release", "requirements-release.in").split()
    install = " ".join(re.findall(r"pip install (.*)", text)).split()
    for package in ("PySide6-Essentials", "certifi", "capstone", "pefile"):
        assert [p for p in pins if p.startswith(package + "==")] == [p for p in install if p.startswith(package)]
    gui = step(text, "pytest, the window")
    assert "pytest -q -rs tests/builder/gui" in gui and "QT_QPA_PLATFORM: offscreen" in gui
    # a missing Qt is an error: test_window.py would only skip itself
    assert gui.index("import certifi, PySide6.QtWidgets") < gui.index("pytest -q")
    assert "pytest -q tests/builder tests/release --ignore=tests/builder/gui" in text
    linux = step(text, "the libraries that Qt loads")
    for name in ("libegl1", "libgl1", "libglib2.0-0", "libxkbcommon0", "libdbus-1-3", "libfontconfig1"):
        assert f" {name}" in linux


def test_ci_steps_of_several_commands_run_in_bash():
    """PowerShell, Windows' default, goes on after a command that failed and reports only the last one. And a step that
    names no shell gets a bash that doesn't mind a failure in the middle of a pipe."""
    for s in steps_of_all_jobs(CI):
        if "run: |" in s:
            assert "shell: bash" in s or "if: runner.os == 'Linux'" in s, s


def test_ci_gives_qt_fonts_on_windows():
    """The offscreen platform there looks only in QT_QPA_FONTDIR and beside Qt, and would draw boxes."""
    text = script(job("tests", CI), "pytest, the window")
    assert text.index("export QT_QPA_FONTDIR='C:\\Windows\\Fonts'") < text.index("pytest")
    assert 'os.environ.setdefault("QT_QPA_FONTDIR"' in _read("tests", "builder", "gui", "conftest.py")


def test_nothing_waits_for_ever():
    for text in (YML, CI):
        jobs = re.findall(r"(?m)^  ([a-z-]+):$", text.split("\njobs:\n")[1])
        assert jobs
        for name in jobs:
            assert re.search(r"(?m)^    timeout-minutes: \d+\b", job(name, text)), name
        assert "timeout-minutes: 20" in step(job("package", text), "package")


def test_ci_keeps_the_package_for_a_try():
    text = job("package", CI)
    assert "windows-latest" in text and "ubuntu-22.04" in text and "macos-15" in text and "fail-fast: false" in text
    assert "if: runner.os != 'macOS'" in step(text, "package")
    keep = step(text, "keep the package")
    assert "actions/upload-artifact@v4" in keep and "retention-days: 7" in keep
    assert "path: ${{ steps.package.outputs.zip || steps.mac.outputs.zip }}" in keep
    assert "if-no-files-found: error" in keep


GH = """gh() {
  case "$1 $2" in
    "release view") echo "$TAG" ;;
    "release download") mkdir -p "$RUNNER_TEMP/kit"; cp "$RUNNER_TEMP"/release/* "$RUNNER_TEMP/kit/" ;;
    *) return 9 ;;
  esac
}
"""


@posix
@pytest.mark.skipif(shutil.which("sha256sum") is None, reason="needs sha256sum")
@pytest.mark.parametrize("fault", ["", "a changed kit", "a kit that is not listed", "another tag"])
def test_ci_takes_the_published_kits_and_checks_them(tmp_path, fault):
    (tmp_path / "release").mkdir()
    sums = ["0" * 64 + "  ff7-recomp-nx-0.2.2-linux-x64.zip"]   # listed, and not downloaded
    for n in ("kit-switch1-0.2.2.zip", "kit-switch2-0.2.2.zip"):
        (tmp_path / "release" / n).write_bytes(n.encode())
        sums.append(hashlib.sha256(n.encode()).hexdigest() + "  " + n)
    if fault == "a changed kit":
        (tmp_path / "release" / "kit-switch2-0.2.2.zip").write_bytes(b"other")
    if fault == "a kit that is not listed":
        sums.pop()
    (tmp_path / "release" / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n")
    r = bash(tmp_path, GH + script(job("package", CI), "the engine kits of the latest release"),
             TAG="v2.0.10" if fault == "another tag" else "nx-v0.2.2", GITHUB_OUTPUT=str(tmp_path / "out.txt"))
    assert (r.returncode == 0) == (not fault), (r.stdout, r.stderr)
    if fault:
        assert not (tmp_path / "out.txt").exists()
    else:
        assert (tmp_path / "out.txt").read_text() == "version=0.2.2\n"
        assert sorted(os.listdir(tmp_path / "kit")) == ["kit-switch1-0.2.2.zip", "kit-switch2-0.2.2.zip"]


# ---- the actions' steps ---------------------------------------------------------------------------------------------
@posix
def test_the_builders_version_is_written(tmp_path):
    (tmp_path / "builder" / "ff7nx").mkdir(parents=True)
    r = bash(tmp_path, script(FREEZE, "the builder's version"), V="0.3.0-rc1")
    assert r.returncode == 0, r.stderr
    names = {}
    exec((tmp_path / "builder" / "ff7nx" / "version.py").read_text(), names)
    assert names["BUILDER_VERSION"] == "0.3.0-rc1" and names["__doc__"]


XCB = ["libxcb-cursor.so.0", "libxcb-icccm.so.4", "libxkbcommon-x11.so.0"]


@posix
@pytest.mark.parametrize("without", [None, *XCB])
def test_linux_needs_the_x11_libraries_in_the_bundle(tmp_path, without):
    files = tmp_path / "dist" / "ff7-recomp-nx" / "files"
    qt = files / "PySide6" / "Qt"
    for f in [files / n for n in [*XCB, "libpython3.12.so.1.0"] if n != without] + [
            qt / "lib" / "libQt6XcbQpa.so.6", qt / "plugins" / "platforms" / "libqxcb.so"]:
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(b"")
    needed = " ".join([*XCB, "libc.so.6", "libxcb.so.1"])
    readelf = f"readelf() {{ printf ' 0x1 (NEEDED)  Shared library: [%s]\\n' {needed}; }}\n"
    r = bash(tmp_path, readelf + script(FREEZE, "the libraries for X11 windows are bundled"))
    assert (r.returncode == 0) == (without is None), (r.stdout, r.stderr)
    assert "libpython3.12.so.1.0" in r.stdout   # the top-level list
    if without:
        assert "::error::" in r.stdout and without in r.stdout.split("::error::")[1]


def test_linux_installs_what_qt_loads_before_freezing():
    install = step(FREEZE, "the libraries that Qt's X11 plugin loads")
    assert "libxcb-cursor0" in install and "libxkbcommon-x11-0" in install and "xvfb" in install
    names = [re.search(r"name: (.*)", s) for s in steps(FREEZE)]
    names = [m[1] if m else "" for m in names]
    at = lambda start: next(i for i, n in enumerate(names) if n.startswith(start))  # noqa: E731
    assert at("the libraries that Qt's X11") < at("PyInstaller") < at("the libraries for X11 windows are bundled")
    assert at("the builder's version") < at("PyInstaller")


def _fake_tool(path, source):
    """tests/builder/conftest.py's: a program that runs the Python source, on Windows a real .exe with a child."""
    path_there = os.path.join(ROOT, "tests", "builder", "conftest.py")
    spec = importlib.util.spec_from_file_location("builder_conftest", path_there)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.fake_tool(path, source)


def _check_window(tmp_path, source, platform="xcb", **env):
    """window_check.sh on a stand-in for the packaged window, with Git's bash on Windows, as there."""
    (tmp_path / "temp").mkdir()
    shell = "bash"
    if sys.platform == "win32":   # the bash that Windows itself has is another system's (WSL)
        above = pathlib.Path(shutil.which("git") or "").parents   # Git/cmd, Git/bin or Git/mingw64/bin
        shell = next((str(p / "bin" / "bash.exe") for p in above if (p / "bin" / "bash.exe").is_file()), None)
        if shell is None and not os.environ.get("GITHUB_ACTIONS"):
            pytest.skip("needs Git's bash")
    program = _fake_tool(tmp_path / "ff7-recomp-nx", "import sys\nassert sys.argv[1] == '--self-test'\n" + source)
    r = subprocess.run([shell, WINDOW_CHECK.replace(os.sep, "/"), program, platform], capture_output=True, text=True,
                       timeout=60, env={**os.environ, "RUNNER_TEMP": str(tmp_path / "temp"), **env})
    return r


@pytest.mark.parametrize("lines, status, says", [
    (["PASS the window opens (xcb)", "PASS a safe connection to GitHub"], 0, None),
    (["PASS the window opens (offscreen)"], 0, "xcb"),              # not the system's own platform
    (["PASS the window opens (xcb)", "FAIL LLVM: none"], 1, "exit code 1"),
    ([], 134, "exit code 134"),                                     # Qt ends the program where it finds no screen
])
def test_window_check(tmp_path, lines, status, says):
    r = _check_window(tmp_path, f"open(sys.argv[2], 'a').write({''.join(n + chr(10) for n in lines)!r})\n"
                                f"sys.exit({status})\n")
    assert (r.returncode == 0) == (says is None), (r.stdout, r.stderr)
    for line in lines:
        assert line in r.stdout
    if says:
        assert says in r.stdout.split("::error::")[1]
    assert os.listdir(tmp_path / "temp") == []   # nothing is left behind


ENDLESS = """
import os, subprocess, time
beat = "import sys, time\\nwhile True:\\n    open(sys.argv[1], 'a').write('.')\\n    time.sleep(0.05)"
open(sys.argv[2], "w").write("PASS the window opens (windows)\\n")
new = {} if sys.platform == "win32" else {"start_new_session": True}   # as ff7nx/runner.py starts the builder
subprocess.Popen([sys.executable, "-c", beat, os.environ["BEATS"] + "2"], **new)
exec(beat.replace("sys.argv[1]", "os.environ['BEATS'] + '1'"))
"""


def test_a_window_that_does_not_end_is_reported(tmp_path):
    """On Windows a message box holds the program, and nobody can click it."""
    beats = [tmp_path / "beats1", tmp_path / "beats2"]
    began = time.monotonic()
    r = _check_window(tmp_path, ENDLESS, "windows", WINDOW_CHECK_SECONDS="4", BEATS=str(tmp_path / "beats"))
    assert r.returncode == 1 and time.monotonic() - began < 40, (r.stdout, r.stderr)
    assert "PASS the window opens (windows)" in r.stdout   # what is known
    said = r.stdout.split("::error::")[1]
    assert "did not end within 4 seconds" in said and "message box" in said
    sizes = [b.stat().st_size for b in beats]
    time.sleep(1)
    assert all(sizes) and sizes == [b.stat().st_size for b in beats]   # it and what it started are gone


@posix
@pytest.mark.parametrize("number", ["empty", "gone"])
def test_a_program_that_ends_while_it_is_stopped_is_reported_too(tmp_path, number, monkeypatch):
    """Git's bash, played: the program's folder in /proc is there, and then its Windows number can't be read."""
    copy, log = tmp_path / "window_check.sh", tmp_path / "log"
    text = _read("tools", "release", "window_check.sh")
    assert "/proc/$1/winpid" in text
    copy.write_text(text.replace("/proc/$1", f"{tmp_path}/proc/$1"))
    monkeypatch.setattr(sys.modules[__name__], "WINDOW_CHECK", str(copy))
    for name in ("tasklist", "taskkill"):
        _fake_tool(tmp_path / "bin" / name, f"open({str(log)!r}, 'a').write('called')")
    make = "open(p, 'w').close()" if number == "empty" else "os.mkdir(p)"   # a folder: there, and cat fails
    r = _check_window(tmp_path, "import os, time\n"
                      f"p = os.path.join({str(tmp_path / 'proc')!r}, str(os.getpid()), 'winpid')\n"
                      f"os.makedirs(os.path.dirname(p))\n{make}\ntime.sleep(30)\n", WINDOW_CHECK_SECONDS="2",
                      PATH=f"{tmp_path / 'bin'}{os.pathsep}{os.environ['PATH']}")
    assert r.returncode == 1 and "::error::the window's self-test did not end within 2 seconds" in r.stdout, r.stderr
    assert not log.exists()   # no number, so nothing to look for


def test_window_check_waits_three_minutes():
    assert "${WINDOW_CHECK_SECONDS:-180}" in _read("tools", "release", "window_check.sh")


# ---- macOS ----------------------------------------------------------------------------------------------------------
FILE = """file() { shift; for f; do case "$(head -c 5 "$f")" in MACHO) echo Mach-O ;; *) echo data ;; esac; done; }\n"""
CONTENTS = "ff7-recomp-nx.app/Contents"
QT = CONTENTS + "/Frameworks/PySide6/Qt"
MACHO = [f"{CONTENTS}/MacOS/ff7-recomp-nx", f"{CONTENTS}/MacOS/ff7nx-builder",
         f"{CONTENTS}/Frameworks/Python.framework/Versions/3.12/Python",
         f"{CONTENTS}/Frameworks/capstone/lib/libcapstone.dylib",
         *(f"{QT}/lib/Qt{n}.framework/Versions/A/Qt{n}" for n in ("Core", "DBus", "Gui", "Widgets")),
         f"{CONTENTS}/Frameworks/PySide6/QtCore.abi3.so", f"{QT}/plugins/platforms/libqcocoa.dylib"]


def _tree(folder, names, data=b"MACHO"):
    for n in names:
        path = os.path.join(folder, *n.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        os.chmod(path, 0o755)


def _otool(minos):
    """otool -l: minos for the file whose name holds the key, else 12.0."""
    cases = "".join(f'    *{name}*) v="{v}" ;;\n' for name, v in minos.items())
    return ('otool() {\n  local v=12.0\n  case "$2" in\n' + cases + '  esac\n  [ -n "$v" ] || return 1\n'
            '  printf "      cmd LC_BUILD_VERSION\\n    minos %s\\n" "$v"\n}\n')


@posix
@pytest.mark.parametrize("minos, bad", [({}, None), ({"QtGui.framework": "15.0"}, "QtGui"),
                                        ({"libqcocoa": ""}, "libqcocoa"), ({"clang-23": "14.0"}, None),
                                        ({"lld": "14.4"}, "llvm/bin/lld")])
def test_minos_covers_every_program_and_library(tmp_path, minos, bad):
    _tree(tmp_path / "dist", MACHO)
    _tree(tmp_path / "dist", [f"{CONTENTS}/Resources/base_library.zip"], b"PK")
    _tree(tmp_path / "llvm", ["bin/clang-23", "bin/lld"])
    os.symlink("lld", tmp_path / "llvm" / "bin" / "ld.lld")
    name = "the app's and LLVM's minos"
    floor = re.search(r'FLOOR: "(.*)"', step(job("package"), name))[1]
    assert floor == "14.0"
    r = bash(tmp_path, FILE + _otool(minos) + script(job("package"), name), FLOOR=floor)
    assert (r.returncode == 0) == (bad is None), (r.stdout, r.stderr)
    listed = (tmp_path / "minos.txt").read_text()
    assert len(listed.splitlines()) == len(MACHO) + 2 and "base_library" not in listed
    if bad:
        assert bad in r.stdout.split("::error::")[1]


@posix
def test_minos_wants_qt(tmp_path):
    _tree(tmp_path / "dist", [m for m in MACHO if "QtWidgets" not in m])
    _tree(tmp_path / "llvm", ["bin/clang-23", "bin/lld"])
    r = bash(tmp_path, FILE + _otool({}) + script(job("package"), "the app's and LLVM's minos"), FLOOR="14.0")
    assert r.returncode != 0 and "QtWidgets" in r.stdout.split("::error::")[1]


def test_the_macos_app_is_made_in_this_order():
    names = [re.search(r"(?m)^\s*(?:name|- name|uses): (.*)", "  " + s)[1] for s in steps(job("macos-sign"))]
    want = ["actions/checkout", "actions/setup-python", "the unsigned app and LLVM", "unpack them", "the engine kits",
            "make_package.py --assemble", "sign the app", "notarize the app", "staple", "make_package.py --zip-app",
            "unzip", "Gatekeeper accepts", "the unzipped app's --self-test", "upload to the draft"]
    assert len(names) == len(want) and all(n.startswith(w) for n, w in zip(names, want)), names


def _hand_off(tmp_path, change=lambda t: None):
    """The tar that the package job hands over, made here with change(tar) adding what shouldn't be in it."""
    (tmp_path / "artifact").mkdir()
    with tarfile.open(tmp_path / "artifact" / "macos-unsigned.tar", "w") as t:
        def add(name, kind=tarfile.REGTYPE, target="", data=b"MACHO"):
            info = tarfile.TarInfo(name)
            info.type, info.linkname, info.mode = kind, target, 0o755
            info.size = len(data) if kind == tarfile.REGTYPE else 0
            t.addfile(info, io.BytesIO(data) if info.size else None)
        t.put = add
        for m in MACHO:
            add(m)
        add("llvm/bin/lld")
        add("llvm/bin/ld.lld", tarfile.SYMTYPE, "lld")
        change(t)


@posix
def test_the_hand_off_is_unpacked(tmp_path):
    _hand_off(tmp_path)
    r = bash(tmp_path, script(job("macos-sign"), "unpack them"))
    assert r.returncode == 0, (r.stdout, r.stderr)
    assert sorted(os.listdir(tmp_path / "in")) == ["ff7-recomp-nx.app", "llvm"]
    assert not (tmp_path / "artifact").exists()


@posix
@pytest.mark.parametrize("change, says", [
    (lambda t: t.put("other/file"), "unexpected tar members"), (lambda t: t.put("llvm2"), "unexpected tar members"),
    (lambda t: t.put("/tmp/x"), "unexpected tar members"), (lambda t: t.put("llvm/../../x"), "a tar member holds .."),
    (lambda t: t.put("llvm/bin/away", tarfile.SYMTYPE, "/etc/hosts"), "points outside"),
    (lambda t: t.put("llvm/bin/away", tarfile.SYMTYPE, "../../../x"), "points outside"),
    (lambda t: t.put("llvm/bin/nowhere", tarfile.SYMTYPE, "nothing"), "a symlink points at nothing"),
    (lambda t: t.put("llvm/bin/twin", tarfile.LNKTYPE, "llvm/bin/lld"), "hard links"),
], ids=["another folder", "a like name", "absolute", "dotdot", "link away", "link up", "dangling link", "hard link"])
def test_the_hand_off_is_refused(tmp_path, change, says):
    (tmp_path / "x").write_text("")
    _hand_off(tmp_path, change)
    r = bash(tmp_path, script(job("macos-sign"), "unpack them"))
    assert r.returncode != 0 and says in r.stdout.split("::error::")[-1], (r.stdout, r.stderr)


def _signing(name="sign the app"):
    """The signing step from the certificate's end on: what is signed, how, and the checks."""
    whole = script(job("macos-sign"), name)
    return whole[whole.index('app="$RUNNER_TEMP/'):]


CODESIGN = r"""codesign() {
  local last; for last; do :; done
  case "$1" in
    --force) echo "sign ${last#"$RUNNER_TEMP"/app/} [${*:1:$#-1}]" >> "$RUNNER_TEMP/calls.txt" ;;
    --verify) echo "verify ${last#"$RUNNER_TEMP"/app/} [${*:1:$#-1}]" >> "$RUNNER_TEMP/calls.txt" ;;
    -dv) case "$last" in *$UNTIMED) ;; *) echo "Timestamp=today" >&2 ;; esac
         printf 'Authority=Developer ID Application: X
CodeDirectory flags=0x10000(runtime)
TeamIdentifier=T
' >&2 ;;
  esac
}
"""


def _signed(tmp_path, macho, text=None, **env):
    _tree(tmp_path / "app", macho)
    _tree(tmp_path / "app", [f"{CONTENTS}/Resources/base_library.zip", f"{CONTENTS}/Info.plist"], b"PK")
    os.makedirs(tmp_path / "app" / QT / "lib" / "QtCore.framework" / "Versions", exist_ok=True)
    os.symlink("A", tmp_path / "app" / QT / "lib" / "QtCore.framework" / "Versions" / "Current")
    r = bash(tmp_path, FILE + CODESIGN + (text or _signing()), **{"id": "ID", "UNTIMED": "nothing", **env})
    calls = tmp_path / "calls.txt"
    return r, calls.read_text().splitlines() if calls.exists() else []


SIGNED = MACHO + [f"{CONTENTS}/Resources/llvm/bin/clang-23", f"{CONTENTS}/Resources/llvm/bin/lld"]


@posix
def test_signing_goes_from_the_inside_out(tmp_path):
    r, calls = _signed(tmp_path, SIGNED)
    assert r.returncode == 0, (r.stdout, r.stderr)
    signed = [c.split()[1] for c in calls if c.startswith("sign ")]
    main = f"{CONTENTS}/MacOS/ff7-recomp-nx"
    files = [n for n in SIGNED if n != main]
    assert sorted(signed[:len(files)]) == sorted(files)   # every program and library once, but the app's own program
    depths = [n.count("/") for n in signed[:len(files)]]
    assert depths == sorted(depths, reverse=True)
    folders = signed[len(files):-1]
    assert sorted(folders) == sorted({os.path.dirname(n) for n in files if ".framework/Versions/" in n})
    assert signed[-1] == "ff7-recomp-nx.app"
    for c in calls:
        if c.startswith("sign "):
            assert c.endswith("[--force --timestamp --options runtime --sign ID]"), c   # no --deep, no entitlements
    last = max(i for i, c in enumerate(calls) if c.startswith("sign "))
    assert "verify ff7-recomp-nx.app [--verify --deep --strict]" in calls[last:]


@posix
def test_the_trial_is_signed_from_the_inside_out_too(tmp_path):
    """ci.yml's own short version: for that Mac alone, so no identity, no runtime and no timestamp."""
    trial = script(job("package", CI), "sign the macOS app")
    r, calls = _signed(tmp_path, SIGNED, trial)
    assert r.returncode == 0, (r.stdout, r.stderr)
    signed = [c.split()[1] for c in calls if c.startswith("sign ")]
    main = f"{CONTENTS}/MacOS/ff7-recomp-nx"
    files = [n for n in SIGNED if n != main]
    folders = {os.path.dirname(n) for n in files if ".framework/Versions/" in n}
    assert sorted(signed[:len(files)]) == sorted(files)
    assert set(signed[len(files):-1]) == folders and signed[-1] == "ff7-recomp-nx.app"
    assert all(c.endswith("[--force --sign -]") for c in calls if c.startswith("sign "))
    assert calls[-1] == "verify ff7-recomp-nx.app [--verify --deep --strict]"
    assert "runtime" not in trial and "secrets" not in trial


def test_the_macos_trial_makes_and_opens_the_app_as_a_release_does():
    text = job("package", CI)
    at = [text.index(p) for p in ("./.github/actions/freeze", "--assemble", "codesign --force", "--zip-app",
                                  "ditto -x -k", "--self-test --console switch1", "window_check.sh",
                                  "actions/upload-artifact")]
    assert at == sorted(at)
    for name in ("make_package.py --assemble", "sign the macOS app", "make_package.py --zip-app",
                 "the unzipped app's --self-test"):
        assert "if: runner.os == 'macOS'" in step(text, name)


@posix
@pytest.mark.parametrize("without", ["ff7nx-builder", "Versions/3.12/Python", "libcapstone", "QtWidgets", "libqcocoa",
                                     "clang-23", "bin/lld"])
def test_signing_wants_every_part(tmp_path, without):
    r, calls = _signed(tmp_path, [n for n in SIGNED if without not in n])
    assert r.returncode != 0 and "::error::no Mach-O file matches" in r.stdout and not calls, (r.stdout, r.stderr)


@posix
def test_a_signature_without_a_timestamp_is_refused(tmp_path):
    r, _ = _signed(tmp_path, SIGNED, UNTIMED="libqcocoa.dylib")
    assert r.returncode != 0 and "libqcocoa.dylib" in r.stdout.split("::error::")[1]


def test_the_ticket_is_in_the_zip():
    sign = job("macos-sign")
    notarize, staple, pack = (step(sign, n) for n in ("notarize the app", "staple", "make_package.py --zip-app"))
    assert "ditto -c -k --keepParent" in notarize and '[ "$status" = Accepted ]' in notarize
    assert staple.index("stapler staple") < staple.index("stapler validate")
    assert "ff7-recomp-nx.app/Contents/CodeResources" in pack
    checked = step(sign, "Gatekeeper accepts")
    for part in ("com.apple.quarantine", "spctl --assess --type execute -vv", "source=Notarized Developer ID",
                 "codesign --verify --deep --strict", "stapler validate", "llvm/bin/clang", "llvm/bin/lld",
                 "assessments enabled"):
        assert part in checked, part


def test_uploads_go_to_a_draft_only():
    uploads = [s for s in steps_of_all_jobs(YML) if "gh release upload" in s]
    assert len(uploads) == 3   # Windows and Linux, macOS, the checksums
    for s in uploads:
        assert s.index("--json isDraft --jq .isDraft)\" = true ]") < s.index("gh release upload")
    assert not re.search(r"gh release (create|edit|delete)", YML + CI) and "gh release upload" not in CI


def test_checksums_expect_five_assets():
    ck = job("checksums")
    assert "-eq 5" in ck and "-eq 4" not in ck
    assert "the five assets' checksums" in ck
    for kit in KITS:
        assert f'--pattern "{kit}"' in ck, kit
    assert "five assets" in YML.split("\nname: release")[0]
    assert "four assets" not in YML


@posix
@pytest.mark.parametrize("sources", ["ff7-recomp-nx-0.3.0-third-party-sources.tar.gz", None])
def test_no_checksums_without_the_sources_the_notices_promise(tmp_path, sources):
    ck, name = job("checksums"), "the third-party sources are on the draft"
    assert [s for s in steps(ck) if "name: " in s][0] == step(ck, name)   # before anything is made or uploaded
    names = ["kit-switch1-0.3.0.zip", "kit-switch2-0.3.0.zip", *([sources] if sources else []),
             *(f"ff7-recomp-nx-0.3.0-{n}.zip" for n in ("windows-x64", "macos-arm64", "linux-x64"))]
    gh = f"""gh() {{ [ "$1 $2 $3" = "release view nx-v0.3.0" ] && printf '%s\\n' {' '.join(names)}; }}\n"""
    r = bash(tmp_path, gh + script(ck, name), TAG="nx-v0.3.0")
    assert (r.returncode == 0) == bool(sources), (r.stdout, r.stderr)
    if not sources:
        said = r.stdout.split("::error::")[1]
        assert "nx-v0.3.0 has no *-third-party-sources.tar.gz" in said and "docs/RELEASING.md" in said
    assert "ff7-recomp-nx-<version>-third-party-sources.tar.gz" in _read("tools", "release", "THIRD-PARTY-NOTICES.md")


def test_the_sources_are_attached_before_the_workflow_runs():
    text = _read("docs", "RELEASING.md")
    assert text.index("**Attach the third-party source archive**") < text.index("**Run the release workflow**")
    assert re.search(r"attach the source archive\s+\(step 4\), and run `release\.yml`", text)


def test_header_names_both_kits():
    head = YML.split("\nname: release")[0]
    assert "kit-switch1-<V>.zip" in head and "kit-switch2-<V>.zip" in head
    assert "build_kit.sh --console switch1" in head


def test_draft_job_reads_each_kits_console():
    draft = job("draft")
    assert 'unzip -p "kit/$kit" CONSOLE' in draft
    assert "tr -d '\\r\\n'" in draft
    assert "${kc:-switch2}" in draft   # a kit with no CONSOLE file counts as switch2


DEVELOPMENT = open(os.path.join(ROOT, "docs", "DEVELOPMENT.md"), encoding="utf-8").read()


def test_development_package_command_takes_two_kits():
    flat = DEVELOPMENT.replace("\n   ", " ")
    calls = re.findall(r"make_package\.py --os.*", flat)
    assert calls, "DEVELOPMENT.md has no make_package.py command"
    for c in calls:
        assert c.count("--kit ") == 2 and "kit-switch1-<V>.zip" in c and "kit-switch2-<V>.zip" in c, c
    assert "--self-test --console switch1" in DEVELOPMENT and "--console switch2" in DEVELOPMENT


def test_releasing_gates_publishing_on_both_consoles():
    releasing = open(os.path.join(ROOT, "docs", "RELEASING.md"), encoding="utf-8").read()
    assert releasing.index("## Both consoles before publishing") < releasing.index("## The release")
    assert releasing.count("Both consoles before publishing") >= 4   # the section, the candidate step, the release and its publish step


def _kit_check_loop():
    """The draft job's per-kit VERSION and CONSOLE check: its second `for kit` loop, as the step's shell runs it."""
    draft = job("draft")
    start = draft.index('          for kit in "kit-switch1-$V.zip" "kit-switch2-$V.zip"; do\n            kv=')
    end = draft.index("\n          done\n", start) + len("\n          done\n")
    return textwrap.dedent(draft[start:end])


def _make_kit(path, console=None, version="0.2.0"):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("VERSION", version + "\n")
        if console:
            z.writestr("CONSOLE", console + "\n")


def _run_check(tmp_path, *kits):
    """Run the loop under `bash -eo pipefail` (GitHub's shell: bash) with the given kits in ./kit/; the loop is cut to
    the kits named."""
    (tmp_path / "kit").mkdir(exist_ok=True)
    script = _kit_check_loop()
    names = " ".join(f'"{k}"' for k in kits)
    script = script.replace('"kit-switch1-$V.zip" "kit-switch2-$V.zip"', names, 1)
    return subprocess.run(["bash", "-eo", "pipefail", "-c", script], cwd=tmp_path, env={**os.environ, "V": "0.2.0"},
                          capture_output=True, text=True)


needs_unzip = pytest.mark.skipif(shutil.which("unzip") is None or shutil.which("bash") is None,
                                 reason="the draft job's shell check needs bash and unzip")


@needs_unzip
def test_draft_console_check_runs(tmp_path):
    (tmp_path / "kit").mkdir()
    _make_kit(tmp_path / "kit" / "kit-switch1-0.2.0.zip", "switch1")
    _make_kit(tmp_path / "kit" / "kit-switch2-0.2.0.zip")   # no CONSOLE file: a switch2 kit
    r = _run_check(tmp_path, "kit-switch1-0.2.0.zip", "kit-switch2-0.2.0.zip")
    assert r.returncode == 0, (r.stdout, r.stderr)


@needs_unzip
def test_draft_console_check_refuses_a_kit_without_console_named_switch1(tmp_path):
    (tmp_path / "kit").mkdir()
    _make_kit(tmp_path / "kit" / "kit-switch1-0.2.0.zip")
    r = _run_check(tmp_path, "kit-switch1-0.2.0.zip")
    assert r.returncode == 1, (r.returncode, r.stdout, r.stderr)
    assert r.stdout.strip().splitlines() == [
        "::error::kit-switch1-0.2.0.zip's CONSOLE is switch2, not switch1: the kit is named for the other console"]


@needs_unzip
def test_draft_console_check_refuses_an_unreadable_kit(tmp_path):
    (tmp_path / "kit").mkdir()
    (tmp_path / "kit" / "kit-switch2-0.2.0.zip").write_bytes(b"not a zip")
    assert _run_check(tmp_path, "kit-switch2-0.2.0.zip").returncode != 0
