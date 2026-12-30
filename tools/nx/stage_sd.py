#!/usr/bin/env python3
"""Stage the console's SD card files for ff7-recomp-nx, and push them to the console.

usage: stage_sd.py stage <ff7 install> <out> [--console switch1|switch2] [--nro NRO] [--shaders DIR] [--misc DIR]
                         [--test-mods] [--copy]
       stage_sd.py test-mods <data folder> <mods folder>
       stage_sd.py push <out> [--host H] [--port P] [--reseed]

The code is builder/ff7nx/stage.py and ftp.py (shared with the builder); this is the developer's command line: it
stages English only (M4a-R10) with the trace overrides, and checks the install with the builder's check_install.

stage writes, for --console switch2 (the default: FFNx on Vulkan) or switch1 (FFNx on OpenGL ES, switch-mesa; the
launcher on deko3d), <out>/sd/ (builder-owned) and <out>/sd-seed/ (seed-only: FFNx.toml, boosters.txt,
ff7input.cfg, lighting/config.toml and, with --test-mods, mods/profile.xml; ftp writes them only when absent on the
card). Both are laid out as the SD card's root (docs/NX_NOTES.md, the M2 plan's SD layout):
  switch/ff7-recomp-nx/ff7-recomp-nx.nro   the game NRO (default build/nx-game/ff7-recomp-nx.nro; switch1:
                                           build/nx1-game/ff7-recomp-nx.nro)
  ff7-recomp-nx/game/                      the game folder, in the Android app's layout:
    ff7_en.exe                             <install>/ff7/resources/ff7_1.02/ff7_en (the 1.02 US exe)
    data/                                  <install>/ff7/workingdir/data without lang-de/es/fr/ja (English only here)
    ff7input.cfg                           <install>/ff7/workingdir/ff7input.cfg (sd-seed/)
    shaders/*.vk.*                         the SPIR-V shaders (default build/shaders: tools/compile_shaders.sh);
                                           switch1: the OpenGL ES set, *.gles.*, from the same folder
    FFNx.toml                              FFNx's template (external/FFNx/misc) with the Android launcher's settings
                                           (GameInstall.writeFfnxToml, at its defaults) and M2's console settings
                                           (switch1: renderer_backend 1, OpenGL ES; FFNX_OVERRIDES_FOR)
    FFNx.*.toml, lighting/config.toml      FFNx's data tables and its lighting table, as the Android launcher
    save/                                  the game's save folder, empty (the NRO makes it if a sync never sent it)
  ff7-recomp-nx/boosters.txt               (sd-seed/) beside game/, written only if absent (ruling M3-R1)
  ff7-recomp-nx/mods/7thHeaven.var, game/FFNx.template.toml   the two gaps (M4a-R10)
  ff7-recomp-nx/{mods,savestates,achievements}/   empty folders beside game/ (the NRO makes them too)
stage --test-mods also writes the M3 mod test (never committed, made from the player's own install): mods/profile.xml
  (relative paths: HextTest then DataTest), mods/DataTest (a byte-identical copy of the game's KERNEL.BIN, so the
  game boots unchanged and the log shows the redirect) and mods/HextTest (save_anywhere.hext: 6CA3F9 = F9, and
  save_anywhere_late.hext: the same write after Delay=3000). An existing mods/profile.xml is left alone.
The NRO writes its own logs to ff7-recomp-nx/logs/ on the card (nx.log, ff7.log, ff7.prev.log, crash.txt, ff7.crash.log, ff7.closed.log), except
FFNx.log, which FFNx writes to its working folder: ff7-recomp-nx/game/FFNx.log.
The install is the Steam release of FINAL FANTASY VII (app 3837340) and is only read. Staging is incremental: a file
whose size and mtime match its staged copy is not copied again.

test-mods writes only that mod test into any mods folder (tools/run_headless_mac.sh --m3 mods uses it).

push uploads <out>/sd/ to the SD card's root (new or changed files only), then <out>/sd-seed/ seed-only: a seed file already
on the card is kept (--reseed overwrites them). Any failure prints why and exits 1.
"""
import argparse
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "builder"))
from ff7nx import ftp as nxftp  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nx_console  # noqa: E402   the console: --host/--port, else FF7NX_CONSOLE (no default host)
from ff7nx import consoles  # noqa: E402
from ff7nx.check import Install, InputError, check_install  # noqa: E402
from ff7nx.stage import (BOOSTERS_DEFAULT, FFNX_DEV_OVERRIDES, FFNX_OVERRIDES,  # noqa: E402,F401
                         FFNX_OVERRIDES_FOR, GAME_DIR, NRO_DIR, NRO_NAME, Copier, StageError, StageReport,
                         StageSources, ffnx_toml, stage_sd, stage_test_mods, toml_set)
from ff7nx.ftp import push  # noqa: E402,F401

VAR7H = os.path.join(ROOT, "external", "7th-Heaven", "AppUI", "Resources", "7thHeaven.var")


def default_nro(console):
    """The console's game NRO as tools/nx/build_nx.sh --game writes it: build/nx-game (switch2), build/nx1-game
    (switch1)."""
    return os.path.join(ROOT, *consoles.get(console).dev_nro.split("/"))


def stage(install, out, nro=None, shaders=None, misc=None, test_mods=False, languages=("en",), copy=False,
          console="switch2"):
    """The developer's staging: English only, with the trace overrides (M4a-R10). `install` is an Install, or the
    Steam folder (checked with the builder's check_install)."""
    if not isinstance(install, Install):
        install = check_install(install)
    src = StageSources(install,
                       nro or default_nro(console),
                       shaders or os.path.join(ROOT, "build", "shaders"),
                       misc or os.path.join(ROOT, "external", "FFNx", "misc"),
                       VAR7H)
    return stage_sd(src, out, console=console, languages=languages, dev=True, test_mods=test_mods, copy=copy)


def build_parser():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("stage", help="write <out>/sd/ and <out>/sd-seed/ from the install, the NRO and the shaders")
    p.add_argument("install")
    p.add_argument("out")
    p.add_argument("--console", choices=consoles.KEYS, default=consoles.DEFAULT,
                   help="the console: switch2 (default; Vulkan, *.vk.* shaders) or switch1 (OpenGL ES, *.gles.*)")
    p.add_argument("--nro", help="the game NRO (default build/nx-game/ff7-recomp-nx.nro; switch1: build/nx1-game/...)")
    p.add_argument("--shaders", help="the compiled shaders (default build/shaders)")
    p.add_argument("--misc", help="FFNx's misc folder: FFNx.toml and its tables (default external/FFNx/misc)")
    p.add_argument("--copy", action="store_true",
                   help="copy files instead of hard-linking them to the install (a link shares the install's inode)")
    p.add_argument("--test-mods", action="store_true",
                   help="also write mods/profile.xml (seed), DataTest and HextTest (M3 mod test, made from the install)")
    p = sub.add_parser("test-mods", help="write the M3 mod test (profile.xml, DataTest, HextTest) into a mods folder")
    p.add_argument("data", help="the game's data folder (it holds lang-en/kernel/KERNEL.BIN)")
    p.add_argument("mods")
    p = sub.add_parser("push", help="upload <out>/sd/ and <out>/sd-seed/ (seed-only) to the console's SD card (FTP)")
    p.add_argument("out")
    p.add_argument("--host", help="the console (default: FF7NX_CONSOLE's host: the environment or tools/env.local.sh)")
    p.add_argument("--port", type=int, help=f"its FTP port (default: FF7NX_CONSOLE's, else {nxftp.DEFAULT_PORT})")
    p.add_argument("--reseed", action="store_true", help="overwrite the card's seed files (FFNx.toml, boosters.txt, ...)")
    return ap


def main(argv=None):
    ap = build_parser()
    a = ap.parse_args(argv)
    if a.cmd == "push":
        nx_console.resolve(ap, a, nxftp.DEFAULT_PORT)
    try:
        if a.cmd == "stage":
            stage(a.install, a.out, a.nro, a.shaders, a.misc, a.test_mods, copy=a.copy, console=a.console)
        elif a.cmd == "test-mods":
            stage_test_mods(Copier(), a.data, a.mods)
        else:
            push(a.out, a.host, a.port, reseed=a.reseed)
    except (StageError, InputError) as e:
        print(f"stage_sd.py {a.cmd}: {e}", file=sys.stderr)
        return 1
    except Exception as e:   # ftp's errors (FtpToolError, ftplib/socket errors) and OS errors, said plainly
        print(f"stage_sd.py {a.cmd}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
