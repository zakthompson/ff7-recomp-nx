#!/usr/bin/env python3
"""ff7nx_build: build ff7-recomp-nx (Switch 1 or Switch 2) from your own FINAL FANTASY VII (Steam) and the engine kit.

usage: ff7nx_build.py --kit KIT --ff7 DIR [--console switch1|switch2] [--out DIR] [--work DIR] [--llvm DIR] [--sd DIR]
                      [--ftp HOST:PORT] [--jobs N] [--guest-debug] [--languages en,fr,de,es] [--reseed] [--copy]
                      [--allow-toolchain-mismatch] [--version]
       ff7nx_build.py --push-only --out DIR [--sd DIR] [--ftp HOST:PORT] [--reseed]
       ff7nx_build.py --self-test [--kit KIT] [--console switch1|switch2] [--llvm DIR]
       ff7nx_build.py   (no arguments, from a terminal: the guided start)
(the frozen app, ff7nx-builder, takes the same; its --kit defaults to the package's kit for the console,
kit/kit-switch1-*.zip or kit/kit-switch2-*.zip)

The console (rule D2): --console if given, else the CONSOLE of the --kit given, else switch2 (0.1.0's command lines
keep working; when the package holds both consoles' kits, a line at the start and one at the end then say which console
the files are for). Each console has its own kit (kit-switch1-<VERSION>.zip, kit-switch2-<VERSION>.zip): a --console the
kit is not for is refused with exit 3 at the kit step, before anything is lifted. A kit without CONSOLE is 0.1.0's, a
Switch 2 kit (logged); one whose CONSOLE names another value is refused (exit 3). The stage is the console's (its
shader set, FFNx's renderer), and out/.staged names it.

The steps, in order: check (the FF7 folder: the Steam 1.02 exe and its data), kit (opened, every file checked
against its manifest), toolchain (the bundled LLVM: --llvm DIR, else $FF7NX_LLVM, else the llvm/ folder beside the
builder; compared with the kit's TOOLCHAIN, a warning at most), lift (the exe to C with the kit's lifter; cached),
compile (the C to objects with clang; cached), link (ld.lld with the kit's runtime block, then the NRO written in
Python), stage (out/sd and out/sd-seed, laid out as the SD card's root), with --sd DIR the copy to a folder (the SD
card's root in the PC's reader: ff7nx/sdcopy.py, with the push's rules) and, with --ftp, the push to the console's FTP
server. No devkitPro is needed. --allow-toolchain-mismatch is accepted for old scripts and ignored (logged): there is
one toolchain. Until check, kit and toolchain have all
passed, nothing is lifted, compiled or staged: the only writes are a zip kit's unpack under <work>/kit/ and
builder.log (when --out exists). A build that succeeds removes the kits unpacked under <work>/kit/ and the object
folders under <work>/obj/ that it did not use (logged `work: removed ...`; ff7nx/prune.py).
With no arguments and an interactive stdin (a player double-clicking the app), the guided start (ff7nx/guided.py) asks
for the console (Switch 1 or Switch 2), the FF7 folder (Steam's are found: ff7nx/steam.py), --sd or --ftp and the
languages, then runs that build; on Windows, the frozen app then waits for Enter before its window closes.
--push-only runs just the push (and with --sd, the copy), of an --out folder a build finished staging (retry a failed push, or push a card
built earlier): no check, kit, toolchain, lift, compile, link or stage. --kit and --ff7 are not needed, and the
build-only options (--kit --ff7 --work --jobs --guest-debug --languages --copy --allow-toolchain-mismatch --llvm)
are ignored with it (one log line names them), so a failed build command can be re-run with --push-only added. An --out that was never fully staged (no
.staged marker: a stage that was interrupted, or never ran) is refused with exit 1, and nothing is sent. The card's
console is the marker's (none: 0.1.0's, a Switch 2 card): a --console that differs, or a marker naming a console this
builder does not know, is refused with exit 3, and nothing is sent (a build for the other console that failed before its
stage leaves the last card in --out).
Every step logs `[builder] <step>: ...` here and in <out>/builder.log.
--self-test checks this machine can build (the lift's packages, clang and ld.lld on a sample, the NRO writer, the kit,
and the lift's Python, --run-script when frozen, on a script in a non-ASCII folder) and prints PASS or FAIL for each
(exit 0: all passed; 1: one failed). It needs no FF7 folder and writes only to a temporary folder.
`--run-script SCRIPT ARGS...` (not in --help) runs a kit lift script as `python SCRIPT ARGS...` would: the frozen
app is the lift's Python (ff7nx/frozen.py).
--progress (not in --help) is for a program that runs the builder, such as its window: `@ff7nx {json}` lines on stdout
say which step runs, how far it is and, last, why the builder ended; the end of stdin stops it (ff7nx/events.py).
Exit codes: 0 done; 1 a build step failed; 2 the FF7 folder was refused; 3 the kit or the toolchain was refused;
64 usage; 130 stopped with Ctrl-C ("Stopped.", no traceback).
In the guided start, the push or copy to the card shows a progress line every few seconds instead of each file's line
(builder.log has every file); the command line shows each file.
"""
import argparse
import contextlib
import ftplib
import glob
import multiprocessing
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from ff7nx import check, consoles, events, frozen, ftp, guided, sdcopy, selftest, settings, stage  # noqa: E402
from ff7nx import toolchain  # noqa: E402
from ff7nx import compile as guest  # noqa: E402
from ff7nx import kit as kitmod  # noqa: E402
from ff7nx import lift, link, prune  # noqa: E402
from ff7nx.version import BUILDER_VERSION  # noqa: E402
from ff7nx.kitformat import KitError  # noqa: E402

PYTHON_CMD = frozen.lift_python_cmd()   # runs the kit's lift scripts: this Python (capstone, pefile), or the app
EXIT_OK, EXIT_BUILD, EXIT_INPUT, EXIT_REFUSED, EXIT_USAGE, EXIT_STOPPED = 0, 1, 2, 3, 64, 130
DEFAULT_JOBS = 3          # ruling M4a-R15: FF7NX_JOBS, else 3 (M7 revisits the default for players)
BUILD_ERRORS = (lift.LiftError, guest.CompileError, link.LinkError, stage.StageError, ftp.FtpToolError, ftplib.Error,
                sdcopy.SdCopyError)
# a lift, compile or link that fails with less than this free on the work folder's drive failed for want of space: the
# failed program's half-written files are gone by the time we look (the linker's is the biggest: like the NRO, some 150
# MB), so a disk that was full a moment ago has that much free again
DISK_FULL_BELOW = 200 << 20
PLATFORM = sys.platform   # the guided start's platform (tests set it)
PROGRESS_SECONDS = 5      # the guided start's push or copy: a progress line this often (PushProgress)


def prog():
    """The builder's name on the command line: the frozen app's, or this script's."""
    return "ff7nx-builder" if frozen.is_frozen() else "ff7nx_build.py"


class _UsageError(SystemExit):
    """The usage exit (64), with its message and why (events.KINDS) for the end event."""

    def __init__(self, message, kind):
        super().__init__(EXIT_USAGE)
        self.message, self.kind = message, kind


class _Parser(argparse.ArgumentParser):
    def error(self, message, kind="unknown"):
        self.print_usage(sys.stderr)
        print(f"{self.prog}: error: {message}", file=sys.stderr)
        raise _UsageError(message, kind)


def ftp_target(s):
    try:
        return ftp.parse_target(s)
    except ValueError:
        raise argparse.ArgumentTypeError(f"{s!r} is not HOST:PORT (the console's FTP server, such as "
                                         f"{settings.FTP_EXAMPLE})") from None


class Languages(tuple):
    """--languages' value: the languages staged, and whether English was added to those asked for."""
    english_added = False


def languages(s):
    asked = [x.strip() for x in s.split(",") if x.strip()]
    unknown = [x for x in asked if x not in stage.ALL_LANGS]
    if not asked or unknown:
        raise argparse.ArgumentTypeError(f"{s!r}: the languages are a comma-separated list of "
                                         f"{', '.join(stage.ALL_LANGS)}")
    langs = Languages(dict.fromkeys(["en", *asked]))   # English always: the game does not start without its files
    langs.english_added = "en" not in asked
    return langs


def positive(s):
    if not s.isdigit() or int(s) < 1:
        raise argparse.ArgumentTypeError(f"{s!r} is not a positive number")
    return int(s)


def parse_args(argv, env):
    p = _Parser(prog=prog(), description=__doc__.split("\n")[1],
                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--version", action="version", version=f"ff7nx-builder {BUILDER_VERSION}")
    p.add_argument("--push-only", action="store_true",
                   help="only copy a staged --out folder to --sd DIR and/or push it to --ftp HOST:PORT (no --kit/--ff7 "
                        "needed; build options are ignored)")
    p.add_argument("--self-test", action="store_true",
                   help="check this machine can build (no --ff7 needed): PASS or FAIL for each check")
    p.add_argument("--kit",  help="the engine kit: kit-<console>-<VERSION>.zip (or its unpacked folder; default the "
                                  "package's kit/kit-<console>-*.zip)")
    p.add_argument("--console", choices=consoles.KEYS,
                   help="the console the build is for (default: the --kit's own, else switch2); a kit for the other "
                        "console is refused")
    p.add_argument("--ff7",  help="your FINAL FANTASY VII folder (Steam)")
    p.add_argument("--out", default="ff7nx-out", help="where the SD card's files go (default ./ff7nx-out)")
    p.add_argument("--work", help="the caches: unpacked kit, lift, objects, link (default <out>/.work)")
    p.add_argument("--sd", metavar="DIR", help="copy out/ to this folder, laid out as the SD card's root (the card's "
                                                "root in this computer's reader); with or without --ftp")
    p.add_argument("--ftp", type=ftp_target, metavar="HOST:PORT", help="push out/ to the console's FTP server")
    p.add_argument("--jobs", type=positive, help=f"parallel compiles (default $FF7NX_JOBS, else {DEFAULT_JOBS})")
    p.add_argument("--guest-debug", action="store_true", help="keep -g in the game code's compile (changes no instructions)")
    p.add_argument("--languages", type=languages, metavar="en,fr,de,es",
                   help=f"the game languages staged (default {','.join(stage.DEFAULT_LANGS)}); English is always "
                        "included")
    p.add_argument("--reseed", action="store_true",
                   help="with --sd or --ftp: overwrite the card's seed files (FFNx.toml, boosters.txt, ...)")
    p.add_argument("--llvm", metavar="DIR",
                   help="the LLVM folder (bin/clang, bin/ld.lld; default $FF7NX_LLVM, else llvm/ beside the builder)")
    p.add_argument("--allow-toolchain-mismatch", action="store_true",
                   help="ignored: this builder has one toolchain (accepted for old scripts)")
    p.add_argument("--copy", action="store_true", help="stage copies, never hard links into the FF7 folder")
    # --progress is taken out here (main reads it), not declared: argparse would then refuse --p, short for --push-only
    a = p.parse_args([x for x in argv if x != events.OPTION])
    a.kit_error = a.kit_default = None
    if a.self_test:
        return a
    if a.reseed and not (a.ftp or a.sd):
        p.error("--reseed overwrites the card's seed files during the push: it needs --sd DIR or --ftp HOST:PORT")
    if a.sd and PLATFORM == "win32":
        a.sd = settings.drive_root(a.sd)   # "E:" alone is the drive's current folder, not the card's root
    if a.sd:
        if sdcopy.inside(a.sd, a.out):
            p.error(f"--sd {a.sd} is inside --out {a.out}: give the SD card's folder (its root)")
        if not os.path.isdir(a.sd):
            p.error(f"--sd {a.sd}: no such folder (is the SD card in?)", kind="card_gone")
    if a.push_only:
        if not (a.ftp or a.sd):
            p.error("--push-only pushes a staged --out folder: it needs --ftp HOST:PORT or --sd DIR")
        given = [f for f, v in (("--kit", a.kit), ("--ff7", a.ff7), ("--work", a.work), ("--jobs", a.jobs),
                                ("--guest-debug", a.guest_debug), ("--languages", a.languages), ("--copy", a.copy),
                                ("--allow-toolchain-mismatch", a.allow_toolchain_mismatch), ("--llvm", a.llvm))
                 if v]
        a.ignored = given
        a.languages, a.jobs_from = stage.DEFAULT_LANGS, None
        return a
    # rule D2: --console, else a --kit's own CONSOLE (a.want stays None: read at the kit step), else switch2
    a.want = a.console or (None if a.kit else consoles.DEFAULT)
    a.other_consoles = _other_consoles(a)
    if not a.kit:   # the package's kit for the console: kit/kit-<console>-*.zip beside the app (several, or none:
        try:        # refused at the kit step when frozen; from source, none is a usage error)
            a.kit = a.kit_default = frozen.default_kit(frozen.app_dir(), a.want)
        except KitError as e:
            a.kit_error = e
        if not a.kit and not a.kit_error and frozen.is_frozen():
            a.kit_error = KitError(frozen.no_kit_message(frozen.app_dir(), a.want))
    if (not a.kit and not a.kit_error) or not a.ff7:
        p.error("the following arguments are required: " + ", ".join(
            f for f, v in (("--kit", a.kit or a.kit_error), ("--ff7", a.ff7)) if not v))
    if a.languages is None:
        a.languages = stage.DEFAULT_LANGS
    if a.jobs:
        a.jobs_from = "--jobs"
    elif env.get("FF7NX_JOBS"):
        try:
            a.jobs = positive(env["FF7NX_JOBS"])
        except argparse.ArgumentTypeError as e:
            p.error(f"FF7NX_JOBS: {e}")
        a.jobs_from = "FF7NX_JOBS"
    else:
        a.jobs, a.jobs_from = DEFAULT_JOBS, "default"
    return a


def _other_consoles(a):
    """The consoles whose kits the package holds beside the default's, when the default is taken unasked (neither --console
    nor --kit): _build then says which console the files are for. Empty otherwise."""
    if a.console or a.kit:
        return []
    kits = os.path.join(glob.escape(os.path.join(frozen.app_dir(), "kit")), "")
    return [c for c in consoles.KEYS if c != a.want and glob.glob(kits + frozen.kit_glob(c))]


class PushProgress:
    """The guided start's push (--ftp) or copy (--sd) on the screen. A first push is about 2000 files, one `put` line
    each: here each file's line (`put ...`, `kept ...`) goes to builder.log only, and the screen gets a line every
    PROGRESS_SECONDS with the files and MB so far; every other line shows as it is. The command line shows each file,
    as before (a script or a developer reads them)."""
    FILE = re.compile(r"\[builder\] (?:ftp|sd): (put|kept) ")
    SIZE = re.compile(r" \((\d+) bytes\)$")

    def __init__(self, step, clock=time.monotonic):
        self.step, self.clock = step, clock
        self.verb = "sent" if step == "ftp" else "copied"
        self.files = self.kept = self.bytes = 0
        self.shown = clock()

    def screen(self, line):
        """What the screen shows for line, which builder.log keeps as it is: line itself, a progress line, or None."""
        m = self.FILE.match(line)
        if not m:
            return line
        if m.group(1) == "kept":
            self.kept += 1
        else:
            self.files += 1
            size = self.SIZE.search(line)
            self.bytes += int(size.group(1)) if size else 0
        now = self.clock()
        if now - self.shown < PROGRESS_SECONDS:
            return None
        self.shown = now
        kept = f", {self.kept} seed file{'s' * (self.kept != 1)} kept" if self.kept else ""
        return (f"[builder] {self.step}: {self.files} file{'s' * (self.files != 1)} {self.verb} so far "
                f"({self.bytes / (1 << 20):.1f} MB){kept}")


class Log:
    """`[builder] ...` lines to the terminal and to builder.log; lines before the log file opens are kept for it."""

    def __init__(self):
        self.f = None
        self.pending = []
        self.progress = None   # a PushProgress while the guided start pushes or copies
        self.step = None       # the step a Ctrl-C stopped (_build, _push_only), for builder.log
        self.events = events.Events()   # --progress: main's, which writes
        self.failure = None    # (events.KINDS' why, the failure's text) for the end event

    def open(self, path, mode="w"):
        self.f = open(path, mode, encoding="utf-8")
        self.f.writelines(line + "\n" for line in self.pending)
        self.f.flush()
        self.pending = None

    def close(self):
        if self.f:
            self.f.close()

    def _out(self, line, stream):
        shown = line if self.progress is None else self.progress.screen(line)
        if shown is not None:
            self._show(shown, stream)
        self.file_only(line)

    def _show(self, line, stream):
        try:
            try:
                print(line, file=stream, flush=True)
            except UnicodeEncodeError:   # a console that cannot show the text (cp1252): show what it can
                enc = getattr(stream, "encoding", None) or "ascii"
                print(line.encode(enc, errors="replace").decode(enc, errors="replace"), file=stream, flush=True)
        except OSError:
            if not self.events.on:
                raise
            events.reader_gone()

    def file_only(self, line):
        """line to builder.log only (kept for it until it opens)."""
        if self.f:
            self.f.write(line + "\n")
            self.f.flush()
        else:
            self.pending.append(line)

    def __call__(self, msg):
        for line in str(msg).splitlines() or [""]:
            self._out("[builder] " + line, sys.stdout)

    def fail(self, code, step, err, kind="unknown"):
        hint = kind == "blocked" and getattr(err, "hint", "")   # what a player can do, without the compiler's output
        self.failure = kind, hint or str(err)   # first: on a full disk the lines below may not get into builder.log
        lines = str(err).splitlines() or [""]
        self._out(f"[builder] {step}: refused: {lines[0]}" if code in (EXIT_INPUT, EXIT_REFUSED)
                  else f"[builder] {step}: failed: {lines[0]}", sys.stderr)
        for line in lines[1:]:
            self._out("[builder] " + line, sys.stderr)
        return code

    def crashed(self, e):
        """An error nobody expected, with --progress (without it, Python shows the traceback): the traceback, also in
        builder.log, for the end event comes after it."""
        self.failure = self.failure or (events.kind("", e), traceback.format_exception_only(e)[-1].strip())
        for line in "".join(traceback.format_exception(e)).splitlines():
            self._show("[builder] " + line, sys.stderr)
            with contextlib.suppress(OSError):   # the log may be what failed
                self.file_only("[builder] " + line)
        return EXIT_BUILD


class _LineWriter:
    """A stdout for push(): each line it prints goes through the log as `ftp: <line>`; finish() sends a last line that
    had no newline."""

    def __init__(self, log):
        self.log, self.buf, self.stdout = log, "", sys.stdout   # the terminal: not this writer itself

    def write(self, s):
        self.buf += s
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            self.log._out("[builder] ftp: " + line, self.stdout)
        return len(s)

    def flush(self):
        pass   # print(..., flush=True) comes mid-line too: lines go out whole, at their newline or at finish()

    def finish(self):
        if self.buf:
            self.log._out("[builder] ftp: " + self.buf, self.stdout)
            self.buf = ""


def _oserror(e):
    return f"{e.filename + ': ' if e.filename else ''}{e.strerror or e}"


def _work(a):
    return os.path.abspath(a.work) if a.work else os.path.join(os.path.abspath(a.out), ".work")


def _why(a, step, e):
    """events.kind(step, e), but what the error may not say is looked for: a card that went during the copy (macOS: no
    permission to make the card's folder again; Windows: not ready, which is no permission too), and a disk that is full
    for the programs that a step runs (DISK_FULL_BELOW)."""
    if step == "sd" and isinstance(e, OSError) and not os.path.isdir(a.sd):
        return "card_gone"
    kind = events.kind(step, e)
    if step in events.CHILD_STEPS and kind != "disk_full":
        with contextlib.suppress(OSError):
            if shutil.disk_usage(_work(a)).free < DISK_FULL_BELOW:
                return "disk_full"
    return kind


def _interactive():
    """Whether stdin is a terminal (a player at the keyboard), not a pipe or a file."""
    try:
        return bool(sys.stdin) and sys.stdin.isatty()
    except (AttributeError, ValueError, OSError):
        return False


def _cmdline(argv):
    return subprocess.list2cmdline(argv) if PLATFORM == "win32" else shlex.join(argv)


def _guided(env):
    """The guided start: the questions (guided.run_guided), then main with the command line they make. On Windows the
    frozen app's window closes when it exits, so it waits for Enter first."""
    def ask(prompt):
        sys.stdout.flush()
        return input(prompt)

    def say(msg):
        print(msg, flush=True)

    code = EXIT_USAGE
    try:
        try:
            argv = guided.run_guided(ask, say, PLATFORM, env, os.path.expanduser("~"))
        except (EOFError, KeyboardInterrupt):
            say("")
            say("Stopped: nothing was built.")
            return code
        say(f"Starting: {prog()} {_cmdline(argv)}")
        say("")
        try:
            code = main(argv, env, guided_run=True)
        except KeyboardInterrupt:   # Ctrl-C: said, no traceback
            say("")
            say("Stopped.")
            return EXIT_STOPPED
        except Exception:   # shown before the window can close
            traceback.print_exc()
            code = EXIT_BUILD
        say("")
        say(guided.closing(argv, code))
        return code
    finally:
        if PLATFORM == "win32" and frozen.is_frozen():
            try:
                input("Press Enter to close.")
            except (EOFError, KeyboardInterrupt):
                pass


def main(argv=None, env=None, guided_run=False, stdin_stops=False):
    """The builder: argv as on the command line (sys.argv[1:] by default). guided_run: argv is the guided start's
    (its push shows progress lines, not each file; a Ctrl-C is the guided start's to say). stdin_stops: with
    --progress, the end of stdin stops this process (the program's own start; never a test that calls main)."""
    env = os.environ if env is None else env
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] == ["--run-script"]:   # the lift's "python" (frozen.lift_python_cmd): before argparse, hidden
        if len(argv) < 2:
            print(f"{prog()}: error: --run-script SCRIPT [ARGS...]: no SCRIPT", file=sys.stderr)
            return EXIT_USAGE
        return frozen.run_script(argv[1:])
    if not argv and _interactive():
        return _guided(env)
    log = Log()
    try:
        if events.OPTION in argv:
            return _run_with_events(argv, env, log, stdin_stops)
        return _run(argv, env, log, guided_run)
    finally:
        log.close()


def _run_with_events(argv, env, log, stdin_stops):
    """_run with --progress: the event lines beside the log's, and the end event last, whichever way it ends."""
    for stream in (sys.stdout, sys.stderr):   # the reader reads UTF-8, on Windows too
        stream.reconfigure(encoding="utf-8", errors="replace")
    log.events = events.Events(sys.stdout)
    try:
        if stdin_stops:
            events.stop_at_end_of_input()
        try:
            code = _run(argv, env, log)
        except Exception as e:
            code = log.crashed(e)
        if stdin_stops:   # the reader may close stdin once it has read the end
            events.no_more_stops()
    except KeyboardInterrupt:   # before or after what _run catches, or the reader is gone
        code = EXIT_STOPPED
    with contextlib.suppress(OSError):   # a full disk: nothing may come after the end event
        log.close()
    ends = {EXIT_OK: ("ok", ""), EXIT_STOPPED: ("stopped", "Stopped.")}
    why, message = ends.get(code) or log.failure or ("unknown", "")
    with contextlib.suppress(KeyboardInterrupt):   # the reader is gone
        log.events.end(code, why, message)
    return code


def _run(argv, env, log, guided_run=False):
    try:
        a = parse_args(argv, env)
    except SystemExit as e:   # argparse: usage errors (64) and --help (0)
        if isinstance(e, _UsageError):
            log.failure = e.kind, e.message
        return e.code
    a.guided_run = guided_run
    log(f"builder: ff7nx-builder {BUILDER_VERSION}")   # the log's first line; the kit's version follows at "kit:"
    try:
        if a.self_test:
            if selftest.run(env, llvm=a.llvm, kit=a.kit, log=log, console=a.console):
                log.failure = "unknown", "the self-test failed"
                return EXIT_BUILD
            return EXIT_OK
        return _push_only(a, log) if a.push_only else _build(a, env, log)
    except KeyboardInterrupt:   # Ctrl-C on the command line: said as the guided start says it, no traceback
        log.file_only(f"[builder] {log.step + ': ' if log.step else ''}stopped (Ctrl-C)")   # the log's last line
        if guided_run:
            raise   # the guided start says it on the screen (and on Windows waits for Enter)
        log._show("\nStopped.", sys.stdout)
        return EXIT_STOPPED


def _on_progress(log):
    """What a step calls with (done, total): None without --progress, when nothing needs counting."""
    return log.events.progress if log.events.on else None


def _push(a, out, log):
    host, port = a.ftp
    log.events.step("send")
    log(f"ftp: pushing {out}/sd and {out}/sd-seed to {host}:{port}"
        + (" (--reseed: the card's seed files are overwritten)" if a.reseed else ""))
    w = _LineWriter(log)
    log.progress = PushProgress("ftp") if a.guided_run else None
    try:
        with contextlib.redirect_stdout(w):
            sr = ftp.push(out, host, port, reseed=a.reseed, on_progress=_on_progress(log))
    finally:
        w.finish()
        log.progress = None
    log(f"ftp: {sr.uploaded} uploaded, {sr.skipped} unchanged, {sr.kept} seed files kept")


def _copy_sd(a, out, log):
    dest = os.path.abspath(a.sd)
    log.events.step("send")
    log(f"sd: copying {out}/sd and {out}/sd-seed to {dest}"
        + (" (--reseed: the card's seed files are overwritten)" if a.reseed else ""))
    log.progress = PushProgress("sd") if a.guided_run else None
    try:
        rep = sdcopy.install_to(out, dest, a.reseed, log=lambda m: log("sd: " + m),
                                on_progress=_on_progress(log))
    finally:
        log.progress = None
    log(f"sd: {rep.uploaded} copied, {rep.skipped} unchanged, {rep.kept} seed files kept (the card's own)")


def _push_only(a, log):
    t0 = time.time()
    out = os.path.abspath(a.out)
    if os.path.isdir(out):
        log.open(os.path.join(out, "builder.log"), "a")   # append: the build's own log stays
    if a.ignored:
        log(f"push-only: ignoring build options: {', '.join(a.ignored)}")
    try:
        marker = stage.read_marker(out)
    except OSError as e:
        return log.fail(EXIT_BUILD, "ftp", f"{_oserror(e)}: the staging marker could not be read")
    if marker is None:
        return log.fail(EXIT_BUILD, "ftp", f"{out} was never fully staged ({stage.MARKER} is missing): nothing was sent\n"
                        f"Run the build for it first ({prog()} {'' if frozen.is_frozen() else '--kit KIT '}--ff7 DIR "
                        "--out that folder), "
                        "then push with --push-only.")
    first = "ftp" if a.ftp else "sd"
    card = marker.get("console", "switch2")   # no console: 0.1.0's marker, a Switch 2 card
    if card not in consoles.KEYS:
        return log.fail(EXIT_REFUSED, first, f"{out} was staged for the console {card!r}, which this builder does not "
                        f"know ({', '.join(consoles.KEYS)}): nothing was sent (build it again)")
    if a.console and a.console != card:
        return log.fail(EXIT_REFUSED, first, f"{out} was staged for the {consoles.get(card).title}, but --console is "
                        f"{a.console}: nothing was sent (build it for the {consoles.get(a.console).title} first, or "
                        f"give --console {card})")
    log(f"{first}: --push-only: {out} was staged from kit {marker.get('kit', 'unknown')} for the "
        f"{consoles.get(card).title} at {marker.get('staged', 'unknown')}")
    step = "sd"
    try:
        if a.sd:
            _copy_sd(a, out, log)
        step = "ftp"
        if a.ftp:
            _push(a, out, log)
    except KeyboardInterrupt:
        log.step = step
        raise
    except BUILD_ERRORS as e:
        return log.fail(EXIT_BUILD, step, e, _why(a, step, e))
    except OSError as e:
        return log.fail(EXIT_BUILD, step, _oserror(e), _why(a, step, e))
    except EOFError as e:
        return log.fail(EXIT_BUILD, step, "the FTP server closed the connection", _why(a, step, e))
    log(f"done in {time.time() - t0:.0f}s: {out}")
    return EXIT_OK


def _build(a, env, log):
    t0 = time.time()
    out = os.path.abspath(a.out)
    work = _work(a)
    if os.path.isdir(out):
        log.open(os.path.join(out, "builder.log"))
    for c in a.other_consoles:
        log(f"console: this build is for the {consoles.get(a.want).title} (no --console was given). For a "
            f"{consoles.get(c).title}, stop it and add --console {c}")

    # check: the FF7 folder
    try:
        inst = check.check_install(a.ff7)
    except check.InputError as e:
        return log.fail(EXIT_INPUT, "check", e, events.kind("check", e))
    except OSError as e:
        return log.fail(EXIT_INPUT, "check", f"{_oserror(e)}: the FF7 folder could not be read",
                        events.kind("check", e))
    log(f"check: {inst.exe} is the Steam 1.02 exe (SHA-1 {inst.sha1[:12]}); data {inst.data} ({inst.layout} layout)")

    # kit
    if a.kit_error:
        return log.fail(EXIT_REFUSED, "kit", a.kit_error, events.kind("kit", a.kit_error))
    if a.kit_default:
        log(f"kit: the bundled kit {a.kit}" if frozen.is_frozen()
            else f"kit: --kit not given: the package's {a.kit}")
    try:
        kit = kitmod.open_kit(a.kit, work, log=log, console=a.want)
    except KitError as e:
        return log.fail(EXIT_REFUSED, "kit", e, events.kind("kit", e))
    except OSError as e:
        return log.fail(EXIT_REFUSED, "kit", f"{_oserror(e)}: the kit could not be read", events.kind("kit", e))
    if kit.console_note:
        log(f"kit: {kit.console_note}")
    refused = kitmod.console_mismatch(kit, a.want) if a.want else None
    if refused:   # rule D2: before anything is lifted
        return log.fail(EXIT_REFUSED, "kit", refused)
    source = ("console from --console" if a.console
              else "console default switch2: no --console" if a.want
              else "console from the kit: no CONSOLE file" if kit.console_note
              else "console from the kit's CONSOLE")
    log(f"kit: version {kit.version} for the {consoles.get(kit.console).title} ({source}; {kit.root}; "
        f"lift {kit.liftversion}, compile {kit.compileversion})")

    # toolchain
    try:
        tc = toolchain.find_toolchain(env, a.llvm)
    except toolchain.ToolchainError as e:
        return log.fail(EXIT_REFUSED, "toolchain", e, events.kind("toolchain", e))
    except OSError as e:
        return log.fail(EXIT_REFUSED, "toolchain", f"{_oserror(e)}: the LLVM folder could not be read",
                        events.kind("toolchain", e))
    linker = "ld.lld" if tc.ld_flavour == "lld" else "GNU ld"
    log(f"toolchain: LLVM {tc.llvm_version} (clang, {linker}) from {tc.llvm_dir}")
    if a.allow_toolchain_mismatch:
        log(f"toolchain: --allow-toolchain-mismatch is ignored: this builder has one toolchain (LLVM {tc.llvm_version})")
    for w in toolchain.compare(tc, kit.toolchain):
        log(f"toolchain: warning: {w}")

    # from here on, the build writes
    step = "lift"
    log.events.step("translate")
    try:
        os.makedirs(out, exist_ok=True)
        if not log.f:
            log.open(os.path.join(out, "builder.log"))
        try:
            gen = lift.ensure_lift(kit, inst, work, PYTHON_CMD, log=log, on_progress=_on_progress(log))
        except (toolchain.ToolchainError, KitError) as e:   # the lift's Python packages; a kit without manifests
            return log.fail(EXIT_REFUSED, "lift", e, events.kind("lift", e))

        step = "compile"
        log.events.step("build")
        obj_dir = guest.obj_dir_for(work, lift.lift_key(inst.sha1, kit), kit, tc, a.guest_debug)
        log(f"compile: {a.jobs} jobs ({a.jobs_from}), objects in {obj_dir}")
        rep = guest.compile_guest(kit, tc, gen, obj_dir, a.jobs, a.guest_debug, log=log,
                                  on_progress=lambda done, total: log.events.progress(done, total + 1))   # and the link
        if a.guest_debug:
            how = " (with -g: --guest-debug)"
        else:   # the --guest-debug hint is for developers: a player's package doesn't say it
            how = "" if frozen.is_frozen() else " (without -g; --guest-debug keeps it)"
        log(f"compile: {rep.compiled} compiled, {rep.reused} reused in {rep.seconds:.0f}s{how}")

        step = "link"
        lr = link.link_nro(kit, tc, rep.objs, work)
        log(f"link: {lr.seconds:.0f}s, .text sha256 {lr.text_sha256}")
        log(f"nro: {lr.nro} ({os.path.getsize(lr.nro)} bytes{'' if lr.changed else ', the same as the last build'})")
        log.events.progress(rep.compiled + 1, rep.compiled + 1)

        step = "stage"
        log.events.step("prepare")
        if getattr(a.languages, "english_added", False):   # the default (stage.DEFAULT_LANGS) is a plain tuple
            log("stage: English is added to the languages: the game does not start without its files")
        sd = os.path.join(kit.root, "sd")
        src = stage.StageSources(install=inst, nro=lr.nro, shaders=os.path.join(sd, "shaders"), misc=sd,
                                 var7h=os.path.join(sd, "7thHeaven.var"))
        stage.stage_sd(src, out, console=kit.console, languages=a.languages, copy=a.copy, kit_version=kit.version,
                       on_progress=_on_progress(log), log=lambda m: log(m if m.startswith("stage:") else "stage: " + m))

        if a.sd:
            step = "sd"
            _copy_sd(a, out, log)
        step = "ftp"
        if a.ftp:
            _push(a, out, log)
        elif not a.sd:
            log(f"ftp: not asked: copy {out}/sd and {out}/sd-seed to the SD card's root (seed files only where the "
                "card has none), or pass --sd DIR or --ftp HOST:PORT")
    except KeyboardInterrupt:   # main says it
        log.step = step
        raise
    except BUILD_ERRORS as e:
        return log.fail(EXIT_BUILD, step, e, _why(a, step, e))
    except OSError as e:   # a file the build reads or writes; the FTP connection (refused, timed out, reset)
        return log.fail(EXIT_BUILD, step, _oserror(e), _why(a, step, e))
    except EOFError as e:   # ftplib: the server closed the connection
        return log.fail(EXIT_BUILD, step, "the FTP server closed the connection", _why(a, step, e))
    # the build succeeded: the kits and objects it did not use go (each logged; one that cannot is left, no error)
    prune.prune_work(work, kit.root, obj_dir, log=lambda m: log("work: " + m))
    log(f"done in {time.time() - t0:.0f}s: {out}")
    for c in a.other_consoles:
        log(f"console: these files are for the {consoles.get(kit.console).title}. For a {consoles.get(c).title}, build "
            f"again with --console {c} and an --out folder of its own")
    return EXIT_OK


if __name__ == "__main__":
    multiprocessing.freeze_support()   # first: a kit lifter's multiprocessing child (spawn) is this app
    sys.exit(main(stdin_stops=True))
