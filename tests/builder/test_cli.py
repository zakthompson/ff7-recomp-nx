"""builder/ff7nx_build.py: the pipeline end to end on a fake kit, a fake install and fakecc.py as LLVM."""
import os
import re
import sys

import pytest

import ff7nx_build
from ff7nx import frozen, stage
from conftest import (COMPILE_ARGS, FAKE_LIFT_SOURCES, FINAL_ARGS, KIT_LLVM, fake_python, fakecc_calls, make_fake_kit,
                      zip_kit,
                      make_fake_llvm, tool, unrunnable, write)


@pytest.fixture
def install(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return steam_install


def args(kit, ff7, tmp_path, *extra, out="out", work=None):
    a = ["--kit", str(kit), "--ff7", str(ff7), "--out", str(tmp_path / out)]
    if work:
        a += ["--work", str(tmp_path / work)]
    return a + list(extra)


def run(argv, llvm, **env):
    return ff7nx_build.main(list(argv) + ["--llvm", str(llvm)], env=env)


def lines(capsys):
    o = capsys.readouterr()
    return o.out + o.err


def test_cli_build_and_rebuild(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 0
    out = lines(capsys)
    nro = tmp_path / "out" / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"
    assert nro.is_file()
    assert (tmp_path / "out" / "sd-seed" / "ff7-recomp-nx" / "game" / "FFNx.toml").is_file()
    assert not (tmp_path / "out" / "sd" / "ff7-recomp-nx" / "game" / "FFNx.toml").exists()
    n = len(FAKE_LIFT_SOURCES)
    stages = ["check: ", "kit: version v0.0.0-test", "toolchain: ", "lift: done in ",
              f"compile: {n} compiled, 0 reused in ", "link: ", "nro: ", "stage: ", "ftp: "]
    log = (tmp_path / "out" / "builder.log").read_text()
    at = [next(i for i, line in enumerate(log.splitlines()) if line.startswith("[builder] " + s)) for s in stages]
    assert at == sorted(at), log
    assert f"compile: {n} compiled, 0 reused in " in out and "(without -g; --guest-debug keeps it)" in out
    assert "[builder] compile: 3 jobs (default)" in out
    work = tmp_path / "out" / ".work"
    assert (work / "kit").exists() is False   # a folder kit is used in place
    assert (work / "guest.rsp").is_file()
    compiles = [c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]
    assert len(compiles) == n and not any("-g" in c for c in compiles)
    link = fakecc_calls(llvm_dir, "ld.lld")[-1]
    assert "@" + os.path.join(str(work), "guest.rsp") in link
    text = next(line for line in out.splitlines() if line.startswith("[builder] link: "))
    assert ".text sha256 " in text

    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 0
    out2 = lines(capsys)
    assert "[builder] lift: cached" in out2 and f"compile: 0 compiled, {n} reused in " in out2
    sha = lambda s: next(line for line in s.splitlines() if "link: " in line).split(".text sha256 ")[1]  # noqa: E731
    assert sha(out) == sha(out2)


NO_OPTIONS = "To build with a window, open ff7-recomp-nx (the app this program came with)."


class _Stdin:
    """A stdin that is a terminal or not, and that nobody may read."""

    def __init__(self, terminal):
        self.terminal = terminal

    def isatty(self):
        return self.terminal

    def read(self, *a):
        pytest.fail("stdin was read")

    readline = read


@pytest.mark.parametrize("terminal", [True, False], ids=["terminal", "pipe"])
@pytest.mark.parametrize("app", [False, True], ids=["source", "windows app"])
def test_cli_no_options_points_at_the_window(terminal, app, monkeypatch, capsys):
    """Nothing is asked and nothing waits for Enter: the window beside the program is where questions are."""
    if app:
        monkeypatch.setattr(sys, "frozen", True, raising=False)
        monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32")
    monkeypatch.setattr(sys, "stdin", _Stdin(terminal))
    monkeypatch.setattr("builtins.input", lambda prompt="": pytest.fail(f"asked: {prompt!r}"))
    assert ff7nx_build.main([], env={}) == 64
    out = capsys.readouterr()
    assert out.out == ""
    assert out.err.startswith(f"usage: {'ff7nx-builder' if app else 'ff7nx_build.py'} [-h]"), out.err
    assert out.err.splitlines()[-1] == NO_OPTIONS
    assert "error:" not in out.err


def test_cli_refuses_a_language_it_does_not_have(capsys):
    assert ff7nx_build.main(["--kit", "k", "--ff7", "f", "--languages", "en,xx"], env={}) == 64
    assert "'en,xx': the languages are a comma-separated list of en, fr, de, es, ja" in lines(capsys)


def test_cli_bad_ftp_address_shows_the_form_of_one(capsys):
    assert ff7nx_build.main(["--push-only", "--ftp", "192.0.2.5"], env={}) == 64
    assert "'192.0.2.5' is not HOST:PORT" in (said := lines(capsys)) and "<console-ip>:5000" in said


def test_cli_the_apps_build_words_are_for_players(install, tmp_path, monkeypatch, capsys):
    """A build in the frozen app (its kit zip and LLVM beside it), whose lines the window's details show: none points
    at --kit, the repo, tools/, pip, --guest-debug or the lift's scripts (run_lift.py and the others: its steps are
    named in words). The copy to the card shows each file. Runs the sh-script fake LLVM (Windows: shims)."""
    app = tmp_path / "app"
    zk = zip_kit(make_fake_kit(tmp_path), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    card = tmp_path / "card"
    card.mkdir()
    out = tmp_path / "out"
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(out), "--sd", str(card)], env={}) == 0
    text = lines(capsys)
    assert f"[builder] kit: the bundled kit {zk}" in text
    assert (card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").is_file()
    for dev in ("--kit", "tools/", "pip install", "repo", "Traceback", "--guest-debug", "-g", ".py"):
        assert dev not in text, dev
    assert "[builder] lift: step 1 of 3: " in text and "[builder] compile: " in text
    put = "[builder] sd: put /switch/ff7-recomp-nx/ff7-recomp-nx.nro ("
    assert put in text and put in (out / "builder.log").read_text(encoding="utf-8")


def test_english_is_always_built():
    assert ff7nx_build.languages("fr") == ("en", "fr")
    assert ff7nx_build.languages("fr,de") == ("en", "fr", "de")
    assert ff7nx_build.languages("de,en") == ("en", "de")


@pytest.mark.parametrize("given,added", [("fr", True), ("en,fr", False)])
def test_cli_says_when_english_is_added(install, kit_dir, llvm_dir, tmp_path, capsys, given, added):
    for code in ("en", "fr"):
        write(str(install / "ff7" / "workingdir" / "data" / f"lang-{code}" / "x.bin"))
    assert run(args(kit_dir, install, tmp_path, "--languages", given), llvm_dir) == 0
    line = "[builder] stage: English is added to the languages: the game does not start without its files"
    assert lines(capsys).splitlines().count(line) == added
    data = tmp_path / "out" / "sd" / "ff7-recomp-nx" / "game" / "data"
    assert (data / "lang-en" / "x.bin").is_file() and (data / "lang-fr" / "x.bin").is_file()


def test_cli_bad_input_exit2_writes_nothing(kit_dir, llvm_dir, tmp_path, capsys):
    empty = tmp_path / "not-ff7"
    empty.mkdir()
    assert run(args(kit_dir, empty, tmp_path, work="work"), llvm_dir) == 2
    assert not (tmp_path / "out").exists() and not (tmp_path / "work").exists()
    assert "No ff7_en game file was found" in lines(capsys)


@pytest.mark.skipif(sys.platform == "win32", reason="chmod(0) leaves a file readable on Windows")
def test_cli_unreadable_exe_exit2(install, kit_dir, llvm_dir, tmp_path, capsys):
    exe = install / "ff7" / "resources" / "ff7_1.02" / "ff7_en"
    exe.chmod(0)
    try:
        assert run(args(kit_dir, install, tmp_path), llvm_dir) == 2
    finally:
        exe.chmod(0o644)
    out = lines(capsys)
    assert "Traceback" not in out and str(exe) in out and "could not be read" in out
    assert not (tmp_path / "out").exists()


def test_toolchain_version_mismatch_warns(install, llvm_dir, tmp_path, capsys):
    """A kit made for another LLVM is built with this one: one warning, never a refusal (one toolchain)."""
    kit = make_fake_kit(tmp_path, llvm="22.1.0", name="kit22")
    assert run(args(kit, install, tmp_path), llvm_dir) == 0
    out = lines(capsys)
    w = [x for x in out.splitlines() if x.startswith("[builder] toolchain: warning: ")]
    assert len(w) == 1 and "22.1.0" in w[0] and KIT_LLVM in w[0], out


def test_allow_toolchain_mismatch_ignored(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert run(args(kit_dir, install, tmp_path, "--allow-toolchain-mismatch"), llvm_dir) == 0
    out = lines(capsys)
    line = (f"[builder] toolchain: --allow-toolchain-mismatch is ignored: this builder has one toolchain "
            f"(LLVM {KIT_LLVM})")
    assert out.count(line) == 1, out
    assert line in (tmp_path / "out" / "builder.log").read_text()


def test_cli_toolchain_line_and_no_devkitpro(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert "DEVKITPRO" not in os.environ
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 0
    assert f"[builder] toolchain: LLVM {KIT_LLVM} (clang, ld.lld) from {llvm_dir}" in lines(capsys)


def test_cli_llvm_from_env(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert ff7nx_build.main(args(kit_dir, install, tmp_path), env={"FF7NX_LLVM": llvm_dir}) == 0
    assert f"(clang, ld.lld) from {llvm_dir}" in lines(capsys)


def test_cli_no_llvm_exit3(install, kit_dir, tmp_path, capsys, monkeypatch):
    monkeypatch.setattr(ff7nx_build.toolchain, "app_dir", lambda: str(tmp_path / "app"))
    assert ff7nx_build.main(args(kit_dir, install, tmp_path), env={}) == 3
    out = lines(capsys)
    assert "[builder] toolchain: refused: " in out and "--llvm" in out and "Traceback" not in out
    assert not (tmp_path / "out" / ".work" / "lift").exists()


def test_old_kit_refused_exit3(install, llvm_dir, tmp_path, capsys):
    kit = make_fake_kit(tmp_path, name="kit-v1", format1=True)
    assert run(args(kit, install, tmp_path), llvm_dir) == 3
    assert ("[builder] kit: refused: this kit is for the devkitPro builder (kit format 1); use the builder that came "
            "with it, or a newer kit") in lines(capsys)


def test_new_kit_reuses_lift_and_objects_by_key(install, llvm_dir, tmp_path, capsys):
    """Review Focus 5: a newer kit with the same lifter (LIFTVERSION) and compile inputs (COMPILEVERSION) keeps the
    player's lift and objects; only the link runs again, with the new runtime block."""
    a = make_fake_kit(tmp_path, name="kit-a", version="v1.0.0", runtime=b"runtime block 1\n")
    b = make_fake_kit(tmp_path, name="kit-b", version="v1.0.1", runtime=b"runtime block 2\n")
    for f in ("LIFTVERSION", "COMPILEVERSION"):
        assert open(os.path.join(a, f)).read() == open(os.path.join(b, f)).read()
    n = len(FAKE_LIFT_SOURCES)
    assert run(args(a, install, tmp_path), llvm_dir) == 0
    assert f"compile: {n} compiled, 0 reused" in lines(capsys)
    assert run(args(b, install, tmp_path), llvm_dir) == 0
    out = lines(capsys)
    assert "[builder] kit: version v1.0.1" in out
    assert "[builder] lift: cached" in out and f"compile: 0 compiled, {n} reused in " in out, out
    link = fakecc_calls(llvm_dir, "ld.lld")[-1]
    assert os.path.join(b, "link", "runtime.o") in [os.path.normpath(a) for a in link]   # @KIT@/link/..., mixed on Windows


def test_cli_toolchain_probe_failure_exit3(install, kit_dir, llvm_dir, tmp_path, capsys):
    unrunnable(tool(llvm_dir, "clang"))   # not executable (not a program, on Windows)
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 3
    out = lines(capsys)
    assert "Traceback" not in out and tool(llvm_dir, "clang") in out


def test_cli_lift_deps_missing_exit3(install, kit_dir, llvm_dir, tmp_path, capsys, monkeypatch):
    bare = fake_python(tmp_path / "bare-python")
    monkeypatch.setattr(ff7nx_build, "PYTHON_CMD", [bare])
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 3
    out = lines(capsys)
    assert "-m pip install capstone pefile" in out
    assert not (tmp_path / "out" / ".work" / "lift").exists()


def test_cli_ftp_arg(kit_dir, llvm_dir, install, tmp_path, capsys):
    a = ff7nx_build.parse_args(args(kit_dir, install, tmp_path, "--ftp", "192.0.2.27:1337"), {})
    assert a.ftp == ("192.0.2.27", 1337)
    assert run(args(kit_dir, install, tmp_path, "--ftp", "hostonly"), llvm_dir) == 64
    assert "HOST:PORT" in lines(capsys)
    assert not (tmp_path / "out").exists()


def test_cli_jobs_default(kit_dir, install, tmp_path):
    base = args(kit_dir, install, tmp_path)
    assert ff7nx_build.parse_args(base, {}).jobs == 3
    assert ff7nx_build.parse_args(base, {"FF7NX_JOBS": "5"}).jobs == 5
    assert ff7nx_build.parse_args(base + ["--jobs", "2"], {"FF7NX_JOBS": "5"}).jobs == 2
    with pytest.raises(SystemExit) as e:
        ff7nx_build.parse_args(base, {"FF7NX_JOBS": "lots"})
    assert e.value.code == 64


def test_cli_copy_and_guest_debug(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert run(args(kit_dir, install, tmp_path, "--copy", "--guest-debug", "--languages", "en"), llvm_dir) == 0
    out = lines(capsys)
    assert "[builder] stage: copying (--copy)" in out
    assert "(with -g: --guest-debug)" in out
    compiles = [c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]
    assert compiles and all("-g" in c for c in compiles)
    data = tmp_path / "out" / "sd" / "ff7-recomp-nx" / "game" / "data"
    exe = install / "ff7" / "resources" / "ff7_1.02" / "ff7_en"
    staged = tmp_path / "out" / "sd" / "ff7-recomp-nx" / "game" / "ff7_en.exe"
    assert os.stat(staged).st_ino != os.stat(exe).st_ino
    assert data.is_dir()


@pytest.mark.parametrize("code", [0, 1, 2, 3, 64])
def test_cli_exit_codes(code, install, tmp_path, capsys):
    llvm = make_fake_llvm(tmp_path)
    kit = make_fake_kit(tmp_path, lift_error=(code == 1))
    ff7 = install
    extra = []
    if code == 2:
        ff7 = tmp_path / "no-ff7"
        ff7.mkdir()
    elif code == 3:
        with open(os.path.join(kit, "link", "runtime.o"), "ab") as f:
            f.write(b"tampered")
    elif code == 64:
        extra = ["--ftp", "hostonly"]
    assert run(args(kit, ff7, tmp_path, *extra), llvm) == code
    out = lines(capsys)
    assert "Traceback" not in out
    nro = tmp_path / "out" / "sd" / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro"
    assert nro.is_file() == (code == 0)
    if code == 1:
        assert "recomp_0001.c" in out and "error: #error" in out
    if code == 3:
        assert "kit file link/runtime.o does not match its manifest" in out


@pytest.fixture
def ftp_server(tmp_path):
    """pyftpdlib on localhost (as tests/nx/test_ftp_sync.py): an anonymous user who may write."""
    import logging
    import threading
    pytest.importorskip("pyftpdlib")
    from pyftpdlib.authorizers import DummyAuthorizer
    from pyftpdlib.handlers import FTPHandler
    from pyftpdlib.servers import FTPServer
    logging.getLogger("pyftpdlib").setLevel(logging.WARNING)
    root = tmp_path / "card"
    root.mkdir()
    auth = DummyAuthorizer()
    auth.add_anonymous(str(root), perm="elradfmwMT")
    srv = FTPServer(("127.0.0.1", 0), type("Handler", (FTPHandler,), {"authorizer": auth}))
    stop = threading.Event()

    def serve():
        while not stop.is_set():
            srv.serve_forever(timeout=0.05, blocking=False, handle_exit=False)
        srv.close_all()

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    yield srv.address[1], root
    stop.set()
    t.join(5)


@pytest.mark.filterwarnings("ignore:write permissions assigned to anonymous user",
                            "ignore::DeprecationWarning:pyftpdlib.handlers.ftp.control")
def test_cli_ftp_push_local(install, kit_dir, llvm_dir, tmp_path, capsys, ftp_server):
    port, card = ftp_server
    write(str(card / "ff7-recomp-nx" / "boosters.txt"), b"speed=2\n")   # the player's own: a seed file kept
    assert run(args(kit_dir, install, tmp_path, "--ftp", f"127.0.0.1:{port}"), llvm_dir) == 0
    out = lines(capsys)
    assert (card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").is_file()
    assert (card / "ff7-recomp-nx" / "game" / "FFNx.toml").is_file()
    assert (card / "ff7-recomp-nx" / "boosters.txt").read_bytes() == b"speed=2\n"
    line = next(x for x in out.splitlines() if re.match(r"\[builder\] ftp: \d+ uploaded", x))
    up = int(line.split()[2])
    assert up > 0 and line.endswith(" uploaded, 0 unchanged, 1 seed files kept"), line
    assert "put /switch/ff7-recomp-nx/ff7-recomp-nx.nro" in (tmp_path / "out" / "builder.log").read_text()
    assert run(args(kit_dir, install, tmp_path, "--ftp", f"127.0.0.1:{port}"), llvm_dir) == 0
    line = next(x for x in lines(capsys).splitlines() if re.match(r"\[builder\] ftp: \d+ uploaded", x))
    assert line.startswith("[builder] ftp: 0 uploaded, ") and line.endswith(" seed files kept"), line


def test_cli_reseed_needs_ftp(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert run(args(kit_dir, install, tmp_path, "--reseed"), llvm_dir) == 64
    assert "--reseed" in lines(capsys)


@pytest.mark.parametrize("which,token", [("compile.args", "@NEWER@"), ("link/final.args", "@NEWER@"),
                                         ("link/final.args", "@GEN@"),   # @GEN@ is mapped for the compile only
                                         ("compile.args", "@OUT@")])     # and @OUT@ for the link only
def test_cli_kit_token_refused_exit3(which, token, install, llvm_dir, tmp_path, capsys):
    extra = [f"-I{token}/x"]
    kit = make_fake_kit(tmp_path, name="kit-token",
                        compile_args=COMPILE_ARGS + (extra if which == "compile.args" else []),
                        final_args=FINAL_ARGS + (extra if which == "link/final.args" else []))
    assert run(args(kit, install, tmp_path), llvm_dir) == 3
    out = lines(capsys)
    assert "Traceback" not in out
    assert f"[builder] kit: refused: kit file {which} uses the token {token}" in out
    work = tmp_path / "out" / ".work"
    assert not (work / "obj").exists() and not (work / "lift").exists()
    assert not [c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]


def test_line_writer_flushes_a_final_partial_line(tmp_path, capsys):
    """push()'s output goes through the log line by line; a last line without a newline is not lost."""
    log = ff7nx_build.Log()
    log.open(str(tmp_path / "builder.log"))
    w = ff7nx_build._LineWriter(log)
    w.write("first\nsecond, no newline")
    w.finish()
    w.finish()   # once only
    log.close()
    assert (tmp_path / "builder.log").read_text() == "[builder] ftp: first\n[builder] ftp: second, no newline\n"


def test_cli_changed_romfs_image_exit3(install, llvm_dir, tmp_path, capsys):
    """A changed romfs image fails the kit's open: exit 3, nothing built (M4b-R29)."""
    kit = make_fake_kit(tmp_path, name="kit-romfs")
    with open(os.path.join(kit, "nro", "romfs.bin"), "wb") as f:
        f.write(b"changed")
    assert run(args(kit, install, tmp_path), llvm_dir) == 3
    out = lines(capsys)
    assert "[builder] kit: refused: kit file nro/romfs.bin does not match its manifest" in out
    assert "Traceback" not in out


# --push-only: just the push, of an out/ that finished staging
@pytest.fixture
def staged_out(tmp_path):
    out = tmp_path / "out"
    write(str(out / "sd" / "x.bin"), b"x")
    return out


@pytest.fixture
def fake_push(monkeypatch):
    calls = []

    def push(out, host, port, reseed=False, on_progress=None):
        calls.append((out, host, port, reseed))
        print("put x.bin")
        return ff7nx_build.ftp.SyncReport(uploaded=1, skipped=0, kept=0)

    monkeypatch.setattr(ff7nx_build.ftp, "push", push)
    return calls


def test_push_only_pushes_a_staged_out(staged_out, fake_push, capsys, monkeypatch):
    write(str(staged_out / ".staged"), b"kit: v9.9\nstaged: 2026-12-14T01:02:03+0000\n")
    for step in (ff7nx_build.check, ff7nx_build.kitmod, ff7nx_build.toolchain, ff7nx_build.lift, ff7nx_build.link,
                 ff7nx_build.stage, ff7nx_build.guest):
        for name in ("check_install", "open_kit", "find_toolchain", "ensure_lift", "link_nro", "stage_sd",
                     "compile_guest"):
            if hasattr(step, name):
                monkeypatch.setattr(step, name, lambda *a, **k: pytest.fail("a build step ran"))
    assert ff7nx_build.main(["--push-only", "--out", str(staged_out), "--ftp", "h:1337", "--reseed"], env={}) == 0
    assert fake_push == [(str(staged_out), "h", 1337, True)]
    out = lines(capsys)
    assert "kit v9.9" in out and "[builder] ftp: put x.bin" in out and "[builder] ftp: 1 uploaded, 0 unchanged, 0 seed" in out
    assert (staged_out / "builder.log").read_text().count("ftp: 1 uploaded") == 1


def test_push_only_refuses_an_unstaged_out(staged_out, fake_push, capsys):
    assert ff7nx_build.main(["--push-only", "--out", str(staged_out), "--ftp", "h:1337"], env={}) == 1
    assert fake_push == []
    msg = lines(capsys)
    assert "never fully staged" in msg and "nothing was sent" in msg and "--kit" in msg


def test_push_only_usage(staged_out, fake_push, capsys):
    assert ff7nx_build.main(["--push-only", "--out", str(staged_out)], env={}) == 64
    assert "--ftp" in lines(capsys)
    assert fake_push == []


def test_kit_and_ff7_still_required_without_push_only(capsys):
    assert ff7nx_build.main(["--out", "o", "--ftp", "h:1"], env={}) == 64
    assert "--kit, --ff7" in lines(capsys)
    assert ff7nx_build.main(["--kit", "k", "--out", "o"], env={}) == 64
    assert "--ff7" in lines(capsys)


def test_push_only_ignores_build_options(staged_out, fake_push, capsys):
    write(str(staged_out / ".staged"), b"kit: v1\nstaged: t\n")
    argv = ["--kit", "k.zip", "--ff7", "x", "--jobs", "2", "--copy", "--languages", "en", "--work", "w",
            "--guest-debug", "--allow-toolchain-mismatch", "--llvm", "l", "--console", "switch2", "--push-only", "--out",
            str(staged_out), "--ftp", "h:1"]
    assert ff7nx_build.main(argv, env={}) == 0
    assert fake_push == [(str(staged_out), "h", 1, False)]
    out = lines(capsys)
    assert ("[builder] push-only: ignoring build options: --kit, --ff7, --work, --jobs, --guest-debug, --languages, "
            "--copy, --allow-toolchain-mismatch, --llvm") in out.splitlines()   # not --console: checked against the card
    assert "was staged from kit v1 for the Switch 2 at t" in out   # a marker without console: 0.1.0's, a Switch 2 card


def test_cli_version(capsys):
    from ff7nx import version
    with pytest.raises(SystemExit) as e:
        ff7nx_build.parse_args(["--version"], {})
    assert e.value.code == 0
    assert capsys.readouterr().out.strip() == f"ff7nx-builder {version.BUILDER_VERSION}"
    assert ff7nx_build.main(["--version"], env={}) == 0
    assert capsys.readouterr().out.strip() == "ff7nx-builder dev"


def test_cli_log_first_line_names_builder(install, kit_dir, llvm_dir, tmp_path, capsys):
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 0
    log = (tmp_path / "out" / "builder.log").read_text().splitlines()
    assert log[0] == "[builder] builder: ff7nx-builder dev"
    assert any(line.startswith("[builder] kit: version ") for line in log[1:])


def test_log_survives_cp1252_console(tmp_path, monkeypatch):
    import io
    raw = io.BytesIO()
    console = io.TextIOWrapper(raw, encoding="cp1252", errors="strict")
    monkeypatch.setattr(sys, "stdout", console)
    log = ff7nx_build.Log()
    log.open(str(tmp_path / "builder.log"))
    log("José → …")
    log.close()
    console.flush()
    assert raw.getvalue().startswith(b"[builder] Jos\xe9 ")
    assert "José → …" in (tmp_path / "builder.log").read_text(encoding="utf-8")


@pytest.mark.parametrize("where", ["lift", "compile"])
def test_cli_ctrl_c_says_stopped(where, install, kit_dir, llvm_dir, tmp_path, capsys, monkeypatch):
    """A build stopped with Ctrl-C: "Stopped.", exit 130, no traceback; builder.log ends with the step it stopped, so
    that a log sent to someone says it was stopped, not just ends."""
    def interrupted(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(ff7nx_build.lift if where == "lift" else ff7nx_build.guest,
                        "ensure_lift" if where == "lift" else "compile_guest", interrupted)
    try:
        code = run(args(kit_dir, install, tmp_path), llvm_dir)
    except KeyboardInterrupt:
        pytest.fail("Ctrl-C escaped main: Python's traceback would show")
    assert code == ff7nx_build.EXIT_STOPPED == 130
    out = capsys.readouterr()
    assert out.out.splitlines()[-1] == "Stopped." and "Traceback" not in out.out + out.err
    log = (tmp_path / "out" / "builder.log").read_text().splitlines()
    assert log[-1] == f"[builder] {where}: stopped (Ctrl-C)", log[-3:]


# ---- S1b Task 7: the builder picks the console (rule D2) ----
def staged(out):
    game = out / "sd" / "ff7-recomp-nx" / "game"
    return (sorted(os.listdir(game / "shaders")),
            (out / "sd-seed" / "ff7-recomp-nx" / "game" / "FFNx.toml").read_text(),
            stage.read_marker(str(out)))


def test_console_from_kit(install, llvm_dir, tmp_path, capsys):
    """No --console: a --kit's CONSOLE picks the console. A Switch 1 kit stages its OpenGL ES set and renderer 1, and
    the kit: line and the staging marker name the console."""
    kit = make_fake_kit(tmp_path, console="switch1")
    assert run(args(kit, install, tmp_path), llvm_dir) == 0
    out = lines(capsys)
    assert re.search(r"^\[builder\] kit: version v0\.0\.0-test for the Switch 1 \(console from the kit's CONSOLE; ",
                     out, re.M), out
    assert "no CONSOLE file" not in out
    shaders, toml, marker = staged(tmp_path / "out")
    assert shaders == ["FFNx.flat.gles.frag"]
    assert "renderer_backend = 1" in toml
    assert marker["console"] == "switch1" and marker["kit"] == "v0.0.0-test"
    # --console switch1 said outright: the same build
    assert run(args(kit, install, tmp_path, "--console", "switch1"), llvm_dir) == 0
    assert "for the Switch 1 (console from --console; " in lines(capsys)


SWITCH1_REFUSAL = ("[builder] kit: refused: this kit is for the Switch 2 (kit-switch2-v0.0.0-test.zip), but the build is "
                   "for the Switch 1: use kit-switch1-<VERSION>.zip, or --console switch2")


def test_console_mismatch_refused(install, llvm_dir, tmp_path, capsys):
    """--console switch1 with a Switch 2 kit: exit 3, one line (P8: log.fail's `kit: refused:` prefix once), before
    anything is lifted. P9: with --work outside --out, --out holds builder.log alone; with the default --work
    (<out>/.work), the zip's unpack under <work>/kit/ is the only other write (no lift, obj, sd/, sd-seed/ or .staged)."""
    zk = zip_kit(make_fake_kit(tmp_path, console="switch2"), str(tmp_path / "kit-switch2-v0.0.0-test.zip"))
    out = tmp_path / "out"
    out.mkdir()   # a rerun's --out: builder.log is written from the start
    assert run(args(zk, install, tmp_path, "--console", "switch1", work="work"), llvm_dir) == 3
    said = lines(capsys).splitlines()
    assert SWITCH1_REFUSAL in said, said
    assert [x for x in said if ": refused: " in x] == [SWITCH1_REFUSAL]   # one line
    assert sorted(os.listdir(out)) == ["builder.log"]
    assert SWITCH1_REFUSAL in (out / "builder.log").read_text().splitlines()
    assert not (tmp_path / "work" / "lift").exists() and not (tmp_path / "work" / "obj").exists()
    # the default --work: the kit's unpack, nothing else
    other = tmp_path / "out2"
    assert run(args(zk, install, tmp_path, "--console", "switch1", out="out2"), llvm_dir) == 3
    assert SWITCH1_REFUSAL in lines(capsys).splitlines()
    for rel in (".work/lift", ".work/obj", "sd", "sd-seed", ".staged"):
        assert not (other / rel).exists(), rel
    assert sorted(os.listdir(other / ".work")) == ["kit"]
    # the other way round: a Switch 1 kit, --console switch2
    k1 = make_fake_kit(tmp_path, console="switch1", name="kit1")
    assert run(args(k1, install, tmp_path, "--console", "switch2", out="out3"), llvm_dir) == 3
    assert ("[builder] kit: refused: this kit is for the Switch 1 (kit-switch1-v0.0.0-test.zip), but the build is for "
            "the Switch 2: use kit-switch2-<VERSION>.zip, or --console switch1") in lines(capsys).splitlines()


def test_old_kit_is_switch2(install, kit_dir, llvm_dir, tmp_path, capsys):
    """A kit without CONSOLE (0.1.0's format) builds as Switch 2, and the log says why (P11); --console switch1 with it
    is refused."""
    assert not os.path.exists(os.path.join(kit_dir, "CONSOLE"))
    assert run(args(kit_dir, install, tmp_path), llvm_dir) == 0
    out = lines(capsys)
    assert "[builder] kit: no CONSOLE file: a Switch 2 kit, 0.1.0's format" in out.splitlines()
    assert "for the Switch 2 (console from the kit: no CONSOLE file; " in out
    shaders, toml, marker = staged(tmp_path / "out")
    assert shaders == ["FFNx.flat.vk.frag"] and "renderer_backend = 5" in toml and marker["console"] == "switch2"
    assert run(args(kit_dir, install, tmp_path, "--console", "switch1", out="o1"), llvm_dir) == 3
    assert "but the build is for the Switch 1" in lines(capsys)


def test_unknown_console_in_kit_refused(install, llvm_dir, tmp_path, capsys):
    """P11: a CONSOLE this builder does not know is refused with exit 3, not read as Switch 2."""
    kit = make_fake_kit(tmp_path, console="switch3")
    assert run(args(kit, install, tmp_path), llvm_dir) == 3
    out = lines(capsys)
    assert ("[builder] kit: refused: kit file CONSOLE names the console 'switch3', which this builder does not know "
            "(switch1, switch2): use the builder that came with this kit") in out.splitlines(), out
    assert not (tmp_path / "out" / ".work" / "lift").exists()


def test_console_option_is_a_known_console(install, kit_dir, tmp_path, capsys):
    assert ff7nx_build.main(args(kit_dir, install, tmp_path, "--console", "switch3"), env={}) == 64
    assert "switch1" in lines(capsys)


# ---- Task 7 review: --push-only checks --console against the card's .staged console ----
def push_only(staged_out, marker, *extra):
    write(str(staged_out / ".staged"), marker)
    return ff7nx_build.main(["--push-only", "--out", str(staged_out), "--ftp", "h:1", *extra], env={})


@pytest.mark.parametrize("staged, asked, title, other", [
    ("switch2", "switch1", "Switch 2", "Switch 1"), ("switch1", "switch2", "Switch 1", "Switch 2")])
def test_push_only_refuses_another_consoles_card(staged, asked, title, other, staged_out, fake_push, capsys):
    """A build for one console that failed before its stage leaves the other console's card in --out: the documented
    retry (the same command with --push-only) must not send it. Exit 3, one line, nothing sent."""
    assert push_only(staged_out, f"kit: v1\nconsole: {staged}\nstaged: t\n".encode(), "--console", asked) == 3
    assert fake_push == []
    refused = [x for x in lines(capsys).splitlines() if ": refused: " in x]
    assert refused == [f"[builder] ftp: refused: {staged_out} was staged for the {title}, but --console is {asked}: "
                       f"nothing was sent (build it for the {other} first, or give --console {staged})"], refused


def test_push_only_console_matches_the_card(staged_out, fake_push, capsys):
    assert push_only(staged_out, b"kit: v1\nconsole: switch1\nstaged: t\n", "--console", "switch1") == 0
    assert fake_push == [(str(staged_out), "h", 1, False)]
    assert "was staged from kit v1 for the Switch 1 at t" in lines(capsys)


def test_push_only_old_marker_is_a_switch2_card(staged_out, fake_push, capsys):
    """0.1.0's marker has no console: a Switch 2 card. --console switch1 refuses it; no --console pushes it, as before."""
    assert push_only(staged_out, b"kit: v1\nstaged: t\n", "--console", "switch1") == 3
    assert fake_push == []
    assert (f"[builder] ftp: refused: {staged_out} was staged for the Switch 2, but --console is switch1: nothing was "
            "sent (build it for the Switch 1 first, or give --console switch2)") in lines(capsys).splitlines()
    assert push_only(staged_out, b"kit: v1\nstaged: t\n") == 0
    assert fake_push == [(str(staged_out), "h", 1, False)]
    assert "was staged from kit v1 for the Switch 2 at t" in lines(capsys)


@pytest.mark.parametrize("extra", [(), ("--console", "switch2")])
def test_push_only_refuses_an_unknown_card_console(extra, staged_out, fake_push, capsys):
    assert push_only(staged_out, b"kit: v1\nconsole: switch3\nstaged: t\n", *extra) == 3
    assert fake_push == []
    refused = [x for x in lines(capsys).splitlines() if ": refused: " in x]
    assert refused == [f"[builder] ftp: refused: {staged_out} was staged for the console 'switch3', which this builder "
                       "does not know (switch1, switch2): nothing was sent (build it again)"], refused


def test_kit_line_console_by_default(install, tmp_path, monkeypatch, capsys):
    """No --kit and no --console: the package's Switch 2 kit, and the kit line says the console is the default."""
    from ff7nx import frozen
    app = tmp_path / "app"
    zip_kit(make_fake_kit(tmp_path, console="switch2"), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    llvm = make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(tmp_path / "out"), "--llvm", llvm], env={}) == 0
    assert "for the Switch 2 (console default switch2: no --console; " in lines(capsys)


@pytest.mark.parametrize("kits, extra, said", [
    (("switch1", "switch2"), (), True),
    (("switch1", "switch2"), ("--console", "switch2"), False),   # it was asked for
    (("switch2",), (), False),                                   # there is nothing to mix up
])
def test_the_default_console_is_said_when_both_kits_are_there(kits, extra, said, install, llvm_dir, tmp_path, monkeypatch,
                                                              capsys):
    """The package holds both consoles' kits: without --console the build is for the Switch 2, as in 0.1.0, and a Switch 1
    owner reads that at the start and again at the end, not only inside the kit line."""
    from ff7nx import frozen
    app = tmp_path / "app"
    (app / "kit").mkdir(parents=True)
    for k in kits:
        zip_kit(make_fake_kit(tmp_path, console=k, name=f"kit-{k}"), str(app / "kit" / f"kit-{k}-v0.0.0-test.zip"))
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    out = tmp_path / "out"
    assert run(["--ff7", str(install), "--out", str(out), *extra], llvm_dir) == 0
    got = lines(capsys).splitlines()
    first = ("[builder] console: this build is for the Switch 2 (no --console was given). "
             "For a Switch 1, stop it and add --console switch1")
    last = ("[builder] console: these files are for the Switch 2. "
            "For a Switch 1, build again with --console switch1 and an --out folder of its own")
    if not said:
        assert not [ln for ln in got if ln.startswith("[builder] console:")]
        return
    assert got[1] == first and got[-1] == last, got
    log = (out / "builder.log").read_text().splitlines()
    assert log[1] == first and log[-1] == last
