#!/usr/bin/env python3
"""Stage the Switch 2's SD card files for ff7-recomp-nx, and push them to the console.

usage: stage_sd.py stage <ff7 install> <out> [--nro NRO] [--shaders DIR] [--misc DIR] [--test-mods]
       stage_sd.py test-mods <data folder> <mods folder>
       stage_sd.py push <out> [--host H] [--port P]

stage writes <out>/sd/, laid out as the SD card's root (docs/NX_NOTES.md, the M2 plan's SD layout):
  switch/ff7-recomp-nx/ff7-recomp-nx.nro   the game NRO (default build/nx-game/ff7-recomp-nx.nro)
  ff7-recomp-nx/game/                      the game folder, in the Android app's layout:
    ff7_en.exe                             <install>/ff7/resources/ff7_1.02/ff7_en (the 1.02 US exe)
    data/                                  <install>/ff7/workingdir/data without lang-de/es/fr/ja
    ff7input.cfg                           <install>/ff7/workingdir/ff7input.cfg
    shaders/*.vk.*                         the SPIR-V shaders (default build/shaders: tools/compile_shaders.sh)
    FFNx.toml                              FFNx's template (external/FFNx/misc) with the Android launcher's settings
                                           (GameInstall.writeFfnxToml, at its defaults) and M2's console settings
    FFNx.*.toml, lighting/config.toml      FFNx's data tables and its lighting table, as the Android launcher
    save/                                  the game's save folder, empty (the NRO makes it if a sync never sent it)
  ff7-recomp-nx/boosters.txt               beside game/, written only if absent (ruling M3-R1)
  ff7-recomp-nx/{mods,savestates,achievements}/   empty folders beside game/ (the NRO makes them too)
stage --test-mods also writes the M3 mod test (never committed, made from the player's own install): mods/profile.xml
  (relative paths: HextTest then DataTest), mods/DataTest (a byte-identical copy of the game's KERNEL.BIN, so the
  game boots unchanged and the log shows the redirect) and mods/HextTest (save_anywhere.hext: 6CA3F9 = F9, and
  save_anywhere_late.hext: the same write after Delay=3000). An existing mods/profile.xml is left alone.
The NRO writes its own logs to ff7-recomp-nx/logs/ on the card (nx.log, ff7.log, ff7.prev.log, crash.txt), except
FFNx.log, which FFNx writes to its working folder: ff7-recomp-nx/game/FFNx.log.
The install is the Steam release of FINAL FANTASY VII (app 3837340) and is only read. Staging is incremental: a file
whose size and mtime match its staged copy is not copied again.

test-mods writes only that mod test into any mods folder (tools/run_headless_mac.sh --m3 mods uses it).

push uploads <out>/sd/ to the SD card's root through tools/nx/ftp.py sync (new or changed files only).
Any failure prints why and exits 1. The builder (M4) reuses stage() and push().
"""
import argparse
import importlib.util
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NRO_NAME = "ff7-recomp-nx.nro"
NRO_DIR = "switch/ff7-recomp-nx"          # sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro
GAME_DIR = "ff7-recomp-nx/game"           # sdmc:/ff7-recomp-nx/game/ (src/nx/nx_log.h NX_GAME_DIR)
SKIP_LANGS = {"lang-de", "lang-es", "lang-fr", "lang-ja"}

# FFNx.toml: the Android launcher's settings (GameInstall.writeFfnxToml with the launcher's defaults: Vulkan, 60 FPS,
# no 2x speed, 16:9 uncropped, English, no Steam, Performance's resolution cap for a 1080p screen), then M2's.
FFNX_OVERRIDES = [
    ("renderer_backend", "5"),             # Vulkan (OunceVK), the only renderer built for the Switch 2
    ("fullscreen", "true"),
    ("ff7_fps_limiter", "3"),              # the launcher's default frame rate (60 FPS)
    ("speedhack_min", "1.0"),
    ("show_fps", "false"),
    ("crt_filter", "false"),
    ("show_version", "false"),
    ("show_renderer_backend", "false"),
    ("enable_steam_achievements", "false"),
    ("trace_achievement", "false"),
    ("game_language", "1"),                # English (lang-en)
    ("aspect_ratio", "2"),                 # 16:9
    ("enable_uncrop", "true"),
    ("internal_resolution_scale", "2"),    # renderScaleCap at Performance 1 for a 1080-line screen
    # M2 (Switch 2): audren's rate, and every music and SFX call traced in FFNx.log for the console checks
    ("external_audio_sample_rate", "48000"),
    ("trace_music", "true"),
    ("trace_sfx", "true"),
]


# boosters.txt beside game/ (src/ffnx_port/boosters.cpp read_defaults): the stock values, one per line
BOOSTERS_DEFAULT = b"speed=1\nencounters=on\nbattle=off\n"


class StageError(Exception):
    pass


def toml_set(toml, key, value):
    """Replace `key = ...` (uncommented, at a line's start) or append it: GameInstall.set's rule."""
    p = re.compile(r"(?m)^" + re.escape(key) + r"\s*=.*$")
    if p.search(toml):
        return p.sub(lambda _m: f"{key} = {value}", toml, count=1)
    return toml + f"\n{key} = {value}\n"


def ffnx_toml(template_text):
    toml = template_text
    for k, v in FFNX_OVERRIDES:
        toml = toml_set(toml, k, v)
    return toml


MOD_XML = """<?xml version="1.0" encoding="utf-8"?>
<ModInfo>
  <ID>{id}</ID>
  <Name>{name}</Name><Author>test</Author><Version>1.0</Version>
</ModInfo>
"""
# engine map section 6.5 (relative paths only: "mods/X" would resolve to mods/mods/X)
TEST_PROFILE = '<Profile Language="en"><Mod Path="HextTest"/><Mod Path="DataTest"/></Profile>\n'
HEXT_SAVE = "M3 hext test: unlock Save in the menu\n6CA3F9 = F9\n"
HEXT_SAVE_LATE = "Delay=3000\n6CA3F9 = F9\n"   # the first line is the title: Delay= still counts as the delay line


class Copier:
    def __init__(self):
        self.copied = self.unchanged = 0
        self.bytes = 0

    def file(self, src, dst):
        st = os.stat(src)
        self.bytes += st.st_size
        try:
            d = os.stat(dst)
            if d.st_size == st.st_size and int(d.st_mtime) == int(st.st_mtime):
                self.unchanged += 1
                return
        except FileNotFoundError:
            pass
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
        self.copied += 1

    def write(self, data, dst):
        """dst holds data (bytes) afterwards; rewritten only when it differs."""
        self.bytes += len(data)
        try:
            with open(dst, "rb") as f:
                if f.read() == data:
                    self.unchanged += 1
                    return
        except FileNotFoundError:
            pass
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(data)
        self.copied += 1

    def tree(self, src, dst, skip_top=()):
        for dirpath, dirnames, filenames in os.walk(src):
            rel = os.path.relpath(dirpath, src)
            if rel == ".":
                dirnames[:] = [d for d in dirnames if d not in skip_top]
            dirnames.sort()
            for n in sorted(filenames):
                self.file(os.path.join(dirpath, n), os.path.join(dst, rel, n) if rel != "." else os.path.join(dst, n))


def _need(path, what, hint):
    if not os.path.exists(path):
        raise StageError(f"missing {what}: {path}\n  {hint}")
    return path


def stage(install, out, nro=None, shaders=None, misc=None, test_mods=False):
    """Write out/sd/ (see the module's doc). Returns the Copier (counts and bytes)."""
    nro = nro or os.path.join(ROOT, "build", "nx-game", NRO_NAME)
    shaders = shaders or os.path.join(ROOT, "build", "shaders")
    misc = misc or os.path.join(ROOT, "external", "FFNx", "misc")
    steam = "Is this the FINAL FANTASY VII (Steam 2026) install folder?"
    exe = _need(os.path.join(install, "ff7", "resources", "ff7_1.02", "ff7_en"), "the 1.02 US exe (ff7_en)", steam)
    data = _need(os.path.join(install, "ff7", "workingdir", "data"), "the game's data folder (data)", steam)
    cfg = _need(os.path.join(install, "ff7", "workingdir", "ff7input.cfg"), "the pad configuration (ff7input.cfg)", steam)
    _need(nro, "the game NRO", "build it first: bash tools/nx/build_switch2.sh --game")
    vk = sorted(n for n in os.listdir(shaders) if ".vk." in n) if os.path.isdir(shaders) else []
    if not vk:
        raise StageError(f"no Vulkan shaders (*.vk.*) in {shaders}\n"
                         "  build them first: bash tools/compile_shaders.sh (bash tools/build_shaderc.sh once before)")
    template = _need(os.path.join(misc, "FFNx.toml"), "FFNx's FFNx.toml template", "set up external/: bash tools/setup.sh")

    sd = os.path.join(out, "sd")
    game = os.path.join(sd, *GAME_DIR.split("/"))
    c = Copier()
    c.file(nro, os.path.join(sd, *NRO_DIR.split("/"), NRO_NAME))
    c.file(exe, os.path.join(game, "ff7_en.exe"))
    c.file(cfg, os.path.join(game, "ff7input.cfg"))
    c.tree(data, os.path.join(game, "data"), skip_top=SKIP_LANGS)
    for n in vk:
        c.file(os.path.join(shaders, n), os.path.join(game, "shaders", n))
    for n in sorted(os.listdir(misc)):
        if n.startswith("FFNx.") and n.endswith(".toml") and n != "FFNx.toml":
            c.file(os.path.join(misc, n), os.path.join(game, n))
    with open(template, encoding="utf-8") as f:
        c.write(ffnx_toml(f.read()).encode("utf-8"), os.path.join(game, "FFNx.toml"))
    # the game's save folder (C:\FF7\save): FFNx changes into it at the menu. Empty, so a sync (files only) never sends
    # it: the NRO makes it at start too (src/nx/nx_main.c).
    os.makedirs(os.path.join(game, "save"), exist_ok=True)
    lighting = os.path.join(misc, "FFNx.lighting.toml")
    if os.path.isfile(lighting):   # FFNx reads its lighting table from lighting/config.toml (GameInstall.writeLightingConfig)
        with open(lighting, "rb") as f:
            c.write(f.read(), os.path.join(game, "lighting", "config.toml"))
    # M3-R1: the folders beside game/ (empty: a sync sends files only, the NRO makes them too) and boosters.txt, kept if
    # already staged (it holds the player's own choices)
    root = os.path.join(sd, "ff7-recomp-nx")
    for d in ("mods", "savestates", "achievements"):
        os.makedirs(os.path.join(root, d), exist_ok=True)
    if test_mods:
        stage_test_mods(c, data, os.path.join(root, "mods"))
    boosters = os.path.join(root, "boosters.txt")
    if not os.path.exists(boosters):
        c.write(BOOSTERS_DEFAULT, boosters)
    print(f"staged {sd}: {c.copied} copied, {c.unchanged} unchanged, {c.bytes / 1048576:.1f} MB in all "
          f"(game folder {GAME_DIR}, NRO {NRO_DIR}/{NRO_NAME})")
    return c


def _find_ci(base, *parts):
    """base/parts with each component matched case-insensitively (the Steam data folder's case varies), or None."""
    cur = base
    for part in parts:
        try:
            names = os.listdir(cur)
        except OSError:
            return None
        hit = next((n for n in names if n.lower() == part.lower()), None)
        if hit is None:
            return None
        cur = os.path.join(cur, hit)
    return cur


def stage_test_mods(c, data, mods):
    """mods/{profile.xml, DataTest, HextTest} for the M3 mod test (engine map 6.5). Made from the install's own
    KERNEL.BIN at staging time; nothing here is a committed file."""
    kernel = _find_ci(data, "lang-en", "kernel", "KERNEL.BIN")
    if not kernel:
        raise StageError(f"--test-mods: no lang-en/kernel/KERNEL.BIN under {data}")
    c.write(MOD_XML.format(id="00000000-0000-0000-0000-0000000000a1", name="M3 data test").encode(),
            os.path.join(mods, "DataTest", "mod.xml"))
    c.file(kernel, os.path.join(mods, "DataTest", "data", "lang-en", "kernel", "KERNEL.BIN"))
    c.write(MOD_XML.format(id="00000000-0000-0000-0000-0000000000a2", name="M3 hext test").encode(),
            os.path.join(mods, "HextTest", "mod.xml"))
    c.write(HEXT_SAVE.encode(), os.path.join(mods, "HextTest", "hext", "save_anywhere.hext"))
    c.write(HEXT_SAVE_LATE.encode(), os.path.join(mods, "HextTest", "hext", "save_anywhere_late.hext"))
    profile = os.path.join(mods, "profile.xml")
    if not os.path.exists(profile):   # a profile the player wrote is theirs
        c.write(TEST_PROFILE.encode(), profile)


def _ftp():
    spec = importlib.util.spec_from_file_location("nx_ftp", os.path.join(os.path.dirname(os.path.abspath(__file__)), "ftp.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def push(out, host, port):
    """ftp.py sync of out/sd/ to the SD card's root. Returns how many files were uploaded."""
    sd = os.path.join(out, "sd")
    if not os.path.isdir(sd):
        raise StageError(f"nothing staged: {sd} is not a folder (run stage first)")
    ftp = _ftp()
    with ftp.connect(host, port) as conn:
        return ftp.sync(conn, sd, "/")


def build_parser():
    ftp = _ftp()   # its DEFAULT_HOST/DEFAULT_PORT: the console's ftpd
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("stage", help="write <out>/sd/ from the install, the NRO and the shaders")
    p.add_argument("install")
    p.add_argument("out")
    p.add_argument("--nro", help="the game NRO (default build/nx-game/ff7-recomp-nx.nro)")
    p.add_argument("--shaders", help="the compiled shaders (default build/shaders)")
    p.add_argument("--misc", help="FFNx's misc folder: FFNx.toml and its tables (default external/FFNx/misc)")
    p.add_argument("--test-mods", action="store_true",
                   help="also write mods/profile.xml, DataTest and HextTest (M3 mod test, made from the install)")
    p = sub.add_parser("test-mods", help="write the M3 mod test (profile.xml, DataTest, HextTest) into a mods folder")
    p.add_argument("data", help="the game's data folder (it holds lang-en/kernel/KERNEL.BIN)")
    p.add_argument("mods")
    p = sub.add_parser("push", help="upload <out>/sd/ to the console's SD card (FTP)")
    p.add_argument("out")
    p.add_argument("--host", default=ftp.DEFAULT_HOST)
    p.add_argument("--port", type=int, default=ftp.DEFAULT_PORT)
    return ap


def main(argv=None):
    a = build_parser().parse_args(argv)
    try:
        if a.cmd == "stage":
            stage(a.install, a.out, a.nro, a.shaders, a.misc, a.test_mods)
        elif a.cmd == "test-mods":
            stage_test_mods(Copier(), a.data, a.mods)
        else:
            push(a.out, a.host, a.port)
    except StageError as e:
        print(f"stage_sd.py {a.cmd}: {e}", file=sys.stderr)
        return 1
    except Exception as e:   # ftp.py's errors (FtpToolError, ftplib/socket errors) and OS errors, said plainly
        print(f"stage_sd.py {a.cmd}: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
