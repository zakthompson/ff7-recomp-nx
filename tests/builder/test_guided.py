"""builder/ff7nx/guided.py: the guided start (no arguments, an interactive stdin), and main's use of it."""
import json
import ntpath
import os
import re
import sys

import pytest

import ff7nx_build
from conftest import make_fake_kit, make_fake_llvm, write, zip_kit
from ff7nx import check, frozen, ftp, guided, steam


@pytest.fixture
def install(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return steam_install

GAME = r"C:\Games\FINAL FANTASY VII"


class Player:
    """ask/say for run_guided: answers given in order; every prompt and message kept."""

    def __init__(self, *answers):
        self.answers = list(answers)
        self.prompts, self.said = [], []
        self.said_before = []   # for each prompt, how many lines had been said

    def ask(self, prompt):
        self.prompts.append(prompt)
        self.said_before.append(len(self.said))
        if not self.answers:
            raise AssertionError(f"no answer left for {prompt!r}; said so far: {self.said}")
        return self.answers.pop(0)

    def say(self, msg):
        self.said.append(msg)

    def text(self):
        return "\n".join(self.said + self.prompts)


@pytest.fixture
def games(monkeypatch):
    """No Steam on this machine unless a test sets found; check_install accepts the folders in ok."""
    state = {"found": [], "ok": {GAME}, "roots": None}

    def find_ff7(roots):
        state["roots"] = roots
        return list(state["found"])

    def check_install(root):
        if root not in state["ok"]:
            raise check.InputError(f"No ff7_en game file was found under {root}.")
        return object()

    monkeypatch.setattr(steam, "find_ff7", find_ff7)
    monkeypatch.setattr(check, "check_install", check_install)
    return state


def run(player, tmp_path, platform="win32", env=None):
    """A Windows player by default (GAME is a Windows path); %LOCALAPPDATA% is <tmp>/local."""
    env = {"LOCALAPPDATA": str(tmp_path / "local")} if env is None else env
    return guided.run_guided(player.ask, player.say, platform, env, str(tmp_path / "home"))


def ddir(tmp_path):
    """run's data_dir: a Windows path (on macOS and Linux, one odd folder name holding backslashes)."""
    return ntpath.join(str(tmp_path / "local"), "ff7-recomp-nx")


def last_json(tmp_path):
    with open(os.path.join(ddir(tmp_path), "last.json"), encoding="utf-8") as f:
        return json.load(f)


def test_data_dir_each_platform():
    assert guided.data_dir("win32", {"LOCALAPPDATA": r"C:\Users\player\AppData\Local"}, r"C:\Users\player") == \
        r"C:\Users\player\AppData\Local\ff7-recomp-nx"
    assert guided.data_dir("darwin", {}, "/Users/player") == "/Users/player/Library/Application Support/ff7-recomp-nx"
    assert guided.data_dir("linux", {}, "/home/player") == "/home/player/.local/share/ff7-recomp-nx"
    assert guided.data_dir("linux", {"XDG_DATA_HOME": "/data/player"}, "/home/player") == "/data/player/ff7-recomp-nx"


def test_prompt_strips_quotes_from_pasted_path(games, tmp_path):
    p = Player("2", f'"{GAME}" ', "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert argv[argv.index("--ff7") + 1] == GAME
    assert len(p.prompts) == 5 and not p.answers   # accepted at once: the FF7 folder asked once
    # single quotes (PowerShell's drag and drop: & 'path') too (a fresh data folder: no last.json)
    p = Player("2", f"& '{GAME}'", "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path / "second")
    assert argv[argv.index("--ff7") + 1] == GAME


def test_prompt_reasks_a_folder_that_is_not_ff7(games, tmp_path):
    p = Player("2", r"C:\Games\Something Else", GAME, "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert argv[argv.index("--ff7") + 1] == GAME
    assert any("No ff7_en game file" in s for s in p.said)


def test_prompt_reasks_bad_ftp_address(games, tmp_path):
    games["found"] = [GAME]
    p = Player("2", "1", "2", "192.0.2.5", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert argv[argv.index("--ftp") + 1] == "192.0.2.5:5000"
    ftp_prompts = [q for q in p.prompts if "<console-ip>:5000" in q]
    assert len(ftp_prompts) == 2, p.prompts
    i = p.said.index(next(s for s in p.said if "192.0.2.5" in s))
    assert "<console-ip>:5000" in p.said[i]


def test_guided_found_games_numbered(games, tmp_path):
    other = r"D:\SteamLibrary\steamapps\common\FINAL FANTASY VII"
    games["found"] = [GAME, other]
    games["ok"].add(other)
    p = Player("2", "2", "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert argv[argv.index("--ff7") + 1] == other
    assert f"  1: {GAME}" in p.said and f"  2: {other}" in p.said
    # the Steam folders asked are the platform's
    assert games["roots"][-1].endswith("Steam")
    # one game found: Enter picks it (n: not last time's settings; Enter: last time's console)
    games["found"] = [GAME]
    argv = run(Player("n", "", "", "2", "192.0.2.5:5000", ""), tmp_path)
    assert argv[argv.index("--ff7") + 1] == GAME


def test_guided_sd_target_and_languages(games, tmp_path):
    card = tmp_path / "card"
    card.mkdir()
    p = Player("2", GAME, "1", str(tmp_path / "unplugged"), f'"{card}" ', "en,xx", " en, fr ")
    argv = run(p, tmp_path)
    dd = ddir(tmp_path)
    assert argv == ["--console", "switch2", "--ff7", GAME, "--out", ntpath.join(dd, "out"), "--work", ntpath.join(dd, "work"),
                    "--languages", "en,fr", "--sd", str(card)]
    text = p.text()
    assert "about 20 minutes" in text and dd in text and "GB" in text
    assert any("unplugged" in s and "is the SD card in" in s for s in p.said)
    assert any("xx" in s for s in p.said)
    # the default language is English (n: not last time's settings)
    argv = run(Player("n", "", GAME, "1", str(card), ""), tmp_path)
    assert argv[argv.index("--languages") + 1] == "en"


def test_guided_offers_last_settings(games, tmp_path):
    card = tmp_path / "card"
    card.mkdir()
    first = run(Player("2", GAME, "1", str(card), "en,de"), tmp_path)
    saved = last_json(tmp_path)
    assert saved["ff7"] == GAME and saved["sd"] == str(card)

    p = Player("")   # Enter: yes
    assert run(p, tmp_path) == first
    assert p.prompts[0].startswith("Use the same settings as last time?")
    assert GAME in "\n".join(p.said) and str(card) in "\n".join(p.said)

    p = Player("y")
    assert run(p, tmp_path) == first

    # no: the questions again
    p = Player("n", "", GAME, "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert "--ftp" in argv and "--sd" not in argv
    assert last_json(tmp_path)["ftp"] == "192.0.2.5:5000"


def test_guided_last_settings_sd_folder_gone(games, tmp_path):
    card = tmp_path / "card"
    card.mkdir()
    run(Player("2", GAME, "1", str(card), ""), tmp_path)
    card.rmdir()
    other = tmp_path / "card2"
    other.mkdir()
    p = Player("y", str(other))   # the folder is asked again
    argv = run(p, tmp_path)
    assert argv[argv.index("--sd") + 1] == str(other)
    assert any("is the SD card in" in s for s in p.said)


def test_guided_corrupt_last_json_asks_again(games, tmp_path):
    os.makedirs(ddir(tmp_path))
    with open(os.path.join(ddir(tmp_path), "last.json"), "w") as f:
        f.write("{not json")
    p = Player("2", GAME, "2", "192.0.2.5:5000", "")
    run(p, tmp_path)
    assert not p.prompts[0].startswith("Use the same settings")


def test_guided_words_are_for_players(games, tmp_path):
    card = tmp_path / "card"
    card.mkdir()
    p = Player("2", GAME, "1", str(card), "")
    run(p, tmp_path)
    text = p.text()
    for dev in ("tools/", "pip", "--kit", "repo", "Traceback"):
        assert dev not in text, dev


# main: no arguments and an interactive stdin
@pytest.fixture
def interactive(monkeypatch):
    monkeypatch.setattr(ff7nx_build, "_interactive", lambda: True)


def test_main_no_args_runs_guided(interactive, monkeypatch, capsys):
    calls = []

    def run_guided(ask, say, platform, env, home):
        calls.append(platform)
        say("hello from the guided start")
        return ["--push-only", "--out", "o"]   # a usage error: no --ftp or --sd

    monkeypatch.setattr(guided, "run_guided", run_guided)
    monkeypatch.setattr("builtins.input", lambda prompt="": pytest.fail("asked to press Enter"))
    assert ff7nx_build.main([], env={}) == 64
    assert calls == [sys.platform]
    out = capsys.readouterr()
    assert "hello from the guided start" in out.out and "--sd" in out.err


def test_main_not_interactive_is_a_usage_error(monkeypatch, capsys):
    monkeypatch.setattr(ff7nx_build, "_interactive", lambda: False)
    monkeypatch.setattr(guided, "run_guided", lambda *a: pytest.fail("guided without a terminal"))
    assert ff7nx_build.main([], env={}) == 64


def test_main_windows_frozen_press_enter_to_close(interactive, monkeypatch, capsys):
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32")
    monkeypatch.setattr(guided, "run_guided", lambda *a: ["--version"])
    prompts = []
    monkeypatch.setattr("builtins.input", lambda prompt="": prompts.append(prompt) or "")
    assert ff7nx_build.main([], env={}) == 0
    assert prompts == ["Press Enter to close."]
    assert frozen.is_frozen()


def test_main_guided_stopped_still_waits_on_windows(interactive, monkeypatch, capsys):
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32")

    def run_guided(*a):
        raise EOFError

    monkeypatch.setattr(guided, "run_guided", run_guided)
    prompts = []

    def press(prompt=""):
        prompts.append(prompt)
        raise EOFError

    monkeypatch.setattr("builtins.input", press)
    assert ff7nx_build.main([], env={}) == 64
    assert prompts == ["Press Enter to close."]
    assert "nothing was built" in capsys.readouterr().out


# ---- review follow-ups ----
def test_guided_last_settings_ff7_folder_moved(games, tmp_path):
    """Steam's "Move install folder": last time's FF7 folder fails the check, so it is asked again (and saved)."""
    moved = r"E:\SteamLibrary\steamapps\common\FINAL FANTASY VII"
    run(Player("2", GAME, "2", "192.0.2.5:5000", ""), tmp_path)
    games["ok"] = {moved}
    p = Player("", moved)
    argv = run(p, tmp_path)
    assert argv[argv.index("--ff7") + 1] == moved
    assert any("from last time can't be used now" in s and "No ff7_en game file" in s for s in p.said)
    assert last_json(tmp_path)["ff7"] == moved
    assert run(Player(""), tmp_path) == argv   # the next run: the new folder, no question


def test_guided_same_settings_skips_the_first_build_note(games, tmp_path):
    run(Player("2", GAME, "2", "192.0.2.5:5000", ""), tmp_path)
    p = Player("")
    run(p, tmp_path)
    assert "about 20 minutes" not in p.text()


def test_closing_names_the_log_only_when_it_exists(tmp_path):
    out = tmp_path / "out"
    argv = ["--ff7", "f", "--out", str(out), "--sd", "c"]
    assert "builder.log" not in guided.closing(argv, 3)   # refused before out/ was made
    out.mkdir()
    (out / "builder.log").write_text("[builder] ...\n")
    assert os.path.join(str(out), "builder.log") in guided.closing(argv, 1)


def test_main_guided_ctrl_c_during_the_build(interactive, monkeypatch, capsys):
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32")
    monkeypatch.setattr(guided, "run_guided", lambda *a: ["--ff7", "f"])

    def interrupted(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(ff7nx_build, "parse_args", interrupted)
    prompts = []
    monkeypatch.setattr("builtins.input", lambda prompt="": prompts.append(prompt) or "")
    assert ff7nx_build.main([], env={}) == ff7nx_build.EXIT_STOPPED == 130
    out = capsys.readouterr()
    assert "Stopped." in out.out and "Traceback" not in out.out + out.err
    assert prompts == ["Press Enter to close."]


@pytest.mark.parametrize("where", ["lift", "compile"])
def test_main_guided_ctrl_c_ends_builder_log(where, interactive, install, kit_dir, llvm_dir, tmp_path, monkeypatch,
                                             capsys):
    """B13: a Ctrl-C in the guided start's build leaves builder.log ending with the step it stopped, as the command
    line's does (a log sent to someone says it was stopped, not just ends)."""
    out = tmp_path / "out"
    argv = ["--kit", kit_dir, "--ff7", str(install), "--out", str(out), "--llvm", llvm_dir]
    monkeypatch.setattr(guided, "run_guided", lambda *a: argv)

    def interrupted(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(ff7nx_build.lift if where == "lift" else ff7nx_build.guest,
                        "ensure_lift" if where == "lift" else "compile_guest", interrupted)
    assert ff7nx_build.main([], env={}) == ff7nx_build.EXIT_STOPPED
    assert capsys.readouterr().out.splitlines()[-1] == "Stopped."
    log = (out / "builder.log").read_text().splitlines()
    assert log[-1] == f"[builder] {where}: stopped (Ctrl-C)", log[-3:]


def test_drive_root():
    assert guided.drive_root("E:") == "E:\\" and guided.drive_root("e:") == "e:\\"
    assert guided.drive_root("E:\\") == "E:\\" and guided.drive_root("E:\\SD") == "E:\\SD"
    assert guided.drive_root("/media/card") == "/media/card"
    assert guided.clean_path('"E:"', "win32", r"C:\Users\player") == "E:\\"


def test_guided_build_words_are_for_players(install, tmp_path, monkeypatch, capsys):
    """The whole guided start in a frozen package (its kit zip and LLVM beside the app): neither the questions nor the
    build's lines point at --kit, the repo, tools/, pip, --guest-debug or the lift's scripts (run_lift.py and the
    others: its steps are named in words), and the copy to the card shows no line per file (builder.log has them).
    Runs the sh-script fake LLVM (Windows: Task 14's shims)."""
    app = tmp_path / "app"
    zk = zip_kit(make_fake_kit(tmp_path), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(ff7nx_build, "_interactive", lambda: True)
    monkeypatch.setattr(ff7nx_build, "PLATFORM", "win32" if sys.platform == "win32" else "linux")   # the data folder in tmp_path on both
    monkeypatch.setattr(steam, "find_ff7", lambda roots: [])
    card = tmp_path / "card"
    card.mkdir()
    answers = iter(["2", str(install), "1", str(card), ""] + ([""] if sys.platform == "win32" else []))   # Windows: "Press Enter to close."
    monkeypatch.setattr("builtins.input", lambda prompt="": next(answers))
    assert ff7nx_build.main([], env={"XDG_DATA_HOME": str(tmp_path / "xdg"), "LOCALAPPDATA": str(tmp_path / "xdg")}) == 0
    out = capsys.readouterr()
    text = out.out + out.err
    assert f"[builder] kit: the bundled kit {zk}" in text and "All done." in text
    assert (card / "switch" / "ff7-recomp-nx" / "ff7-recomp-nx.nro").is_file()
    for dev in ("--kit", "tools/", "pip install", "repo", "Traceback", "--guest-debug", "-g", ".py"):
        assert dev not in text, dev
    assert "[builder] lift: step 1 of 3: " in text and "[builder] compile: " in text
    log = (tmp_path / "xdg" / "ff7-recomp-nx" / "out" / "builder.log").read_text(encoding="utf-8")
    assert "[builder] sd: put /switch/ff7-recomp-nx/ff7-recomp-nx.nro (" in log   # every file in the log
    assert "sd: put " not in text and re.search(r"^\[builder\] sd: \d+ copied, ", out.out, re.M)   # not on screen


def test_guided_push_shows_progress_not_each_file(tmp_path, capsys):
    """The guided start's push or copy: a file's line ("put ...", "kept ...") goes to builder.log only; the screen
    gets a progress line every PROGRESS_SECONDS (files and MB so far) and every other line as it is."""
    now = [100.0]
    log = ff7nx_build.Log()
    log.open(str(tmp_path / "builder.log"))
    log.progress = ff7nx_build.PushProgress("sd", clock=lambda: now[0])
    assert ff7nx_build.PROGRESS_SECONDS == 5
    for i in range(12):
        now[0] = 100.0 + i
        log(f"sd: put /ff7-recomp-nx/game/data/f{i} (1048576 bytes)")
    log("sd: kept /ff7-recomp-nx/boosters.txt (seed-only: already on the card)")
    log("sd: sync /out/sd -> /: 12 uploaded, 0 unchanged")
    log.progress = None
    log("sd: put /after (1 bytes)")   # the command line's way: shown
    log.close()
    shown = capsys.readouterr().out.splitlines()
    assert shown == ["[builder] sd: 6 files copied so far (6.0 MB)",
                     "[builder] sd: 11 files copied so far (11.0 MB)",
                     "[builder] sd: sync /out/sd -> /: 12 uploaded, 0 unchanged",
                     "[builder] sd: put /after (1 bytes)"]
    kept = (tmp_path / "builder.log").read_text().splitlines()
    assert len([x for x in kept if x.startswith("[builder] sd: put ")]) == 13
    assert "[builder] sd: kept /ff7-recomp-nx/boosters.txt (seed-only: already on the card)" in kept
    assert not [x for x in kept if "so far" in x]   # builder.log reads as the command line's


def test_guided_ftp_progress_words(tmp_path, capsys):
    now = [0.0]
    p = ff7nx_build.PushProgress("ftp", clock=lambda: now[0])
    assert p.screen("[builder] ftp: put /a (2097152 bytes)") is None
    assert p.screen("[builder] ftp: pushing x") == "[builder] ftp: pushing x"
    now[0] = 5.0
    assert p.screen("[builder] ftp: kept /b (seed-only: already on the card)") == \
        "[builder] ftp: 1 file sent so far (2.0 MB), 1 seed file kept"


def test_parse_target_spaces():
    assert ftp.parse_target(" 192.0.2.5:5000 ") == ("192.0.2.5", 5000)
    assert ftp.parse_target("192.0.2.5 :5000") == ("192.0.2.5", 5000)   # the host keeps no trailing space
    assert ftp.parse_target("192.0.2.5 : 5000") == ("192.0.2.5", 5000)
    for bad in ("192.0 .2.5:5000", "192.0.2.5", ":5000", "192.0.2.5:", "192.0.2.5:0", "192.0.2.5:5 000"):
        with pytest.raises(ValueError):
            ftp.parse_target(bad)


# ---- S1b Task 7: the console question ----
CONSOLE_QUESTION = ["Which console are these files for?", "  1: Nintendo Switch (the original, Lite or OLED)",
                    "  2: Nintendo Switch 2"]


def test_guided_asks_console_first(games, tmp_path):
    """The console is the first question (before the FF7 folder); Switch 1 gets --console switch1 and its own folders,
    out-switch1 and work-switch1 (D2). P7: every line said after the answer that names a console says Switch 1."""
    games["found"] = [GAME]
    p = Player("1", "", "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    dd = ddir(tmp_path)
    assert argv == ["--console", "switch1", "--ff7", GAME, "--out", ntpath.join(dd, "out-switch1"),
                    "--work", ntpath.join(dd, "work-switch1"), "--languages", "en", "--ftp", "192.0.2.5:5000"]
    assert p.said[:3] == CONSOLE_QUESTION and p.prompts[0] == "Type 1 or 2: " and p.said_before[0] == 3
    after = p.said[p.said_before[0]:] + p.prompts[1:]
    named = [x for x in after if "Switch" in x]
    assert named and all("Switch 1" in x and "Switch 2" not in x for x in named), named
    assert any(x.startswith("This makes the ff7-recomp-nx files for your Switch 1") for x in after), after
    assert last_json(tmp_path)["console"] == "switch1"
    # the next start offers it, the console first
    p = Player("")
    assert run(p, tmp_path) == argv
    assert p.said[:2] == ["Last time:", "  Console: Switch 1"]


def test_guided_console_needs_an_answer(games, tmp_path):
    """No last.json: Enter is no answer (the question is asked again); 2 is Switch 2, with today's out and work."""
    p = Player("", "3", "2", GAME, "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    dd = ddir(tmp_path)
    assert p.prompts[:3] == ["Type 1 or 2: "] * 3
    assert argv[:2] == ["--console", "switch2"]
    assert argv[argv.index("--out") + 1] == ntpath.join(dd, "out")
    assert argv[argv.index("--work") + 1] == ntpath.join(dd, "work")


def test_guided_declined_last_json_enter_keeps_its_console(games, tmp_path):
    """Last time's settings declined: Enter at the console question picks last time's console, and the prompt says so."""
    run(Player("1", GAME, "2", "192.0.2.5:5000", ""), tmp_path)
    p = Player("n", "", GAME, "2", "192.0.2.5:5000", "")
    argv = run(p, tmp_path)
    assert p.prompts[1] == "Type 1 or 2 (Enter: Switch 1, as last time): "
    assert argv[:2] == ["--console", "switch1"]
    # 2 still changes it
    argv = run(Player("n", "2", GAME, "2", "192.0.2.5:5000", ""), tmp_path)
    assert argv[:2] == ["--console", "switch2"] and last_json(tmp_path)["console"] == "switch2"


def test_guided_old_last_json_is_switch2(games, tmp_path):
    """0.1.0's last.json has no console: it is offered as Switch 2 (its first line says so), and accepting it builds
    for Switch 2 in today's out and work."""
    os.makedirs(ddir(tmp_path))
    with open(os.path.join(ddir(tmp_path), "last.json"), "w", encoding="utf-8") as f:
        json.dump({"ff7": GAME, "target": "ftp", "ftp": "192.0.2.5:5000", "languages": "en"}, f)
    p = Player("")
    argv = run(p, tmp_path)
    assert p.said[:2] == ["Last time:", "  Console: Switch 2"]
    assert "  Files go to: the Switch 2 at 192.0.2.5:5000 (FTP)" in p.said
    dd = ddir(tmp_path)
    assert argv == ["--console", "switch2", "--ff7", GAME, "--out", ntpath.join(dd, "out"),
                    "--work", ntpath.join(dd, "work"), "--languages", "en", "--ftp", "192.0.2.5:5000"]


def test_guided_last_json_unknown_console_asks_again(games, tmp_path):
    os.makedirs(ddir(tmp_path))
    with open(os.path.join(ddir(tmp_path), "last.json"), "w", encoding="utf-8") as f:
        json.dump({"console": "switch3", "ff7": GAME, "target": "ftp", "ftp": "192.0.2.5:5000", "languages": "en"}, f)
    p = Player("2", GAME, "2", "192.0.2.5:5000", "")
    run(p, tmp_path)
    assert p.prompts[0] == "Type 1 or 2: "
    assert p.said[0] == "Last time's settings name a console this builder doesn't know: the questions again."


def test_closing_names_console(tmp_path):
    for argv, title, other in ((["--console", "switch1"], "Switch 1", "Switch 2"),
                               (["--console", "switch2"], "Switch 2", "Switch 1"), ([], "Switch 2", "Switch 1")):
        for target in (["--sd", "c"], ["--ftp", "h:1"]):
            words = guided.closing(argv + ["--ff7", "f", "--out", str(tmp_path)] + target, 0)
            assert f"your {title}" in words and other not in words, words
