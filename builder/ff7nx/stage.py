"""Staging the console's SD card files, shared by the builder and the dev tool tools/nx/stage_sd.py.

stage_sd(console=...) stages for Switch 2 (the default: FFNx on Vulkan, the *.vk.* shaders) or Switch 1 (OpenGL ES on
switch-mesa, the *.gles.* shaders; FFNX_OVERRIDES_FOR). It writes two folders under `out`, each laid out as the SD
card's root:
  out/sd/       builder-owned, always overwritten (a restage is incremental: a file whose size and mtime match, or that
                is the same hard link, is not copied again):
    switch/ff7-recomp-nx/ff7-recomp-nx.nro
    ff7-recomp-nx/game/{ff7_en.exe, ff7input.cfg, data/ (the chosen lang-* only), shaders/*.vk.* (Switch 1:
                        *.gles.*), FFNx.*.toml, FFNx.template.toml (FFNx's pristine template), save/}
    ff7-recomp-nx/mods/7thHeaven.var, and with test_mods the DataTest and HextTest mods
    ff7-recomp-nx/{mods,savestates,achievements}/ (empty folders)
  out/sd-seed/  seed-only (M4a-R6): the player or the launcher edits these on the card, so ftp writes them only when
                absent there (ftp.push; --reseed overwrites):
    ff7-recomp-nx/game/FFNx.toml   the template plus the launcher's defaults plus the console's NX overrides
    ff7-recomp-nx/boosters.txt, ff7-recomp-nx/game/lighting/config.toml
    ff7-recomp-nx/mods/profile.xml (only with test_mods)
out/.staged   the completion marker (`kit: <version>`, `console: <key>`, `staged: <time>`; one without console is
              0.1.0's, a Switch 2 card), written at the very end of stage_sd and removed at its start: an out/ without
              it was never fully staged (ff7nx_build.py --push-only refuses it). It is in out/ itself, never under sd/
              or sd-seed/, so it never reaches the card.
Files are hard-linked when the source is on the same volume, else copied (said once in the log; M4a-R17).
"""
import os
import time
import re
import shutil
from dataclasses import dataclass

from . import consoles, frozen
from .check import Install

NRO_NAME = "ff7-recomp-nx.nro"
NRO_DIR = "switch/ff7-recomp-nx"          # sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro
GAME_DIR = "ff7-recomp-nx/game"           # sdmc:/ff7-recomp-nx/game/ (src/nx/nx_log.h NX_GAME_DIR)
ALL_LANGS = ("en", "fr", "de", "es", "ja")
DEFAULT_LANGS = ("en", "fr", "de", "es")   # M4a-R10: spec 8; lang-ja is skipped

# FFNx.toml: the Android launcher's settings (GameInstall.writeFfnxToml with the launcher's defaults: Vulkan, 60 FPS,
# no 2x speed, 16:9 uncropped, English, no Steam, Performance's resolution cap for a 1080p screen), then M2's (the dev traces are FFNX_DEV_OVERRIDES).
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
    # M2 (Switch 2): audren's rate (the music and SFX traces are the developer stager's: FFNX_DEV_OVERRIDES)
    ("external_audio_sample_rate", "48000"),
]
# Switch 1 (S1a Task 5): what differs from FFNX_OVERRIDES, in place (the keys keep their order)
FFNX_OVERRIDES_SWITCH1 = {
    "renderer_backend": "1",               # OpenGL, which FFNx maps to OpenGL ES (FFNX_ANDROID): switch-mesa
    "internal_resolution_scale": "2",      # as Switch 2's until the frame-time run (S1a Task 7)
}
# the developer stager's own: every music and SFX call traced in FFNx.log for the console checks (M4a-R10)
FFNX_DEV_OVERRIDES = [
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


def _console(console):
    try:
        consoles.get(console)
    except ValueError as e:
        raise StageError(str(e)) from None
    return console


def FFNX_OVERRIDES_FOR(console):  # noqa: N802 (named as the table it gives)
    """The console's FFNx.toml overrides: Switch 2's FFNX_OVERRIDES, or Switch 1's with FFNX_OVERRIDES_SWITCH1 in."""
    if _console(console) == "switch2":
        return list(FFNX_OVERRIDES)
    return [(k, FFNX_OVERRIDES_SWITCH1.get(k, v)) for k, v in FFNX_OVERRIDES]


def ffnx_toml(template_text, dev=False, console="switch2"):
    toml = template_text
    for k, v in FFNX_OVERRIDES_FOR(console) + (FFNX_DEV_OVERRIDES if dev else []):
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
    # said whatever the reason: another volume, but also a permission error or a FAT/exFAT card (EXDEV, EACCES, EINVAL)
    COPY_NOTE = "stage: copying (the files can't be linked there)"

    def __init__(self, log=print, copy=False, on_file=lambda size: None):
        self.copy = copy   # force copies: no hard link shares an inode with the install
        self.on_file = on_file   # called with a file's size once file() is done with it, linked, copied or unchanged
        self.copied = self.unchanged = 0
        self.bytes = 0
        self.linked = 0
        self.log = log
        self._said = False
        self._said_unlink = False

    def file(self, src, dst):
        """dst is src afterwards: a hard link when one can be made, else a copy (said once)."""
        st = os.stat(src)
        self.bytes += st.st_size
        self._file(src, dst, st)
        self.on_file(st.st_size)

    def _file(self, src, dst, st):
        try:
            d = os.stat(dst)
            linked = (d.st_ino, d.st_dev) == (st.st_ino, st.st_dev)
            if linked and self.copy:   # --copy over an earlier run's hard link: made a copy below
                if not self._said_unlink:
                    self._said_unlink = True
                    self.log("stage: --copy: a staged file was a hard link to the install: replaced by a copy "
                             "(so is every other)")
            elif linked or (d.st_size == st.st_size and int(d.st_mtime) == int(st.st_mtime)):
                self.unchanged += 1
                return
            os.unlink(dst)   # never write through a link into the install
        except FileNotFoundError:
            pass
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        try:
            if self.copy:
                if not self._said:
                    self._said = True
                    self.log("stage: copying (--copy)")
                shutil.copy2(src, dst)
            else:
                os.link(src, dst)
                self.linked += 1
        except OSError as e:
            # any failure to link (another volume, a filesystem without links, no privilege: EXDEV, EPERM, EACCES,
            # EINVAL, ...) falls back to a copy; a copy that fails too raises
            if not self._said:
                self._said = True
                self.log(self.COPY_NOTE)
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
        if os.path.lexists(dst):
            os.unlink(dst)   # never write through a hard link
        with open(dst, "wb") as f:
            f.write(data)
        self.copied += 1

    def tree(self, src, dst, skip_top=()):
        for path, rel in tree_files(src, skip_top):
            self.file(path, os.path.join(dst, rel))


def tree_files(src, skip_top=()):
    """(path, path relative to src) of each file under src, but not in its folders skip_top."""
    for dirpath, dirnames, filenames in os.walk(src):
        rel = os.path.relpath(dirpath, src)
        if rel == ".":
            dirnames[:] = [d for d in dirnames if d not in skip_top]
        dirnames.sort()
        for n in sorted(filenames):
            yield os.path.join(dirpath, n), os.path.join(rel, n) if rel != "." else n


class _Progress:
    """Calls on_progress(done, total) in bytes for the files given: (0, total) at once, then after each. The few small
    files that the builder writes itself are not counted."""

    def __init__(self, files, on_progress):
        self.on_progress, self.done = on_progress, 0
        self.total = sum(os.stat(f).st_size for f in files)
        self.add(0)

    def add(self, n):
        self.done = min(self.done + n, self.total)   # --test-mods' files come on top
        self.on_progress(self.done, self.total)


@dataclass
class StageSources:
    install: Install
    nro: str
    shaders: str
    misc: str                  # FFNx's misc folder: FFNx.toml (the template) and its tables
    var7h: "str | None" = None  # 7thHeaven.var (the 7th Heaven catalogue seed), staged under mods/


@dataclass
class StageReport:
    sd: str
    seed: str
    copied: int
    unchanged: int
    bytes: int
    linked: int


# the frozen app's hints (a player has no repo): the shaders and FFNx.toml come from the kit, the NRO from the link
KIT_DAMAGED = "the kit is damaged; download it again"


def _hint(repo, player):
    return player if frozen.is_frozen() else repo


def _need(path, what, hint):
    if not os.path.exists(path):
        raise StageError(f"missing {what}: {path}\n  {hint}")
    return path


MARKER = ".staged"   # out/.staged: written when stage_sd has finished (see the module's doc)


def read_marker(out):
    """The marker's fields ({"kit": ..., "console": ..., "staged": ...}), or None when out/ has none (never fully
    staged)."""
    try:
        with open(os.path.join(out, MARKER), encoding="utf-8") as f:
            return dict(l.rstrip("\n").split(": ", 1) for l in f if ": " in l)
    except FileNotFoundError:
        return None


# the seed-only files, relative to the card's root (M4a-R6; mods/profile.xml is staged only with test_mods)
SEED_PATHS = ("ff7-recomp-nx/game/FFNx.toml", "ff7-recomp-nx/boosters.txt", "ff7-recomp-nx/game/lighting/config.toml",
              "ff7-recomp-nx/mods/profile.xml")


def stage_sd(src, out, *, console="switch2", languages=DEFAULT_LANGS, dev=False, test_mods=False, copy=False, log=print,
             kit_version=None, on_progress=None):
    """Write out/sd/ (builder-owned) and out/sd-seed/ (seed-only) for `console` (switch2 or switch1); see the module's
    doc. on_progress(done, total): the bytes of the files that are linked or copied, (0, total) before the first."""
    _console(console)
    tag, set_name = consoles.get(console).shader_tag, consoles.get(console).shader_set
    marker = os.path.join(out, MARKER)
    if os.path.lexists(marker):   # an interrupted stage must leave none
        os.unlink(marker)
    inst = src.install
    steam = "Is this the FINAL FANTASY VII (Steam 2026) install folder?"
    exe = _need(inst.exe, "the 1.02 US exe (ff7_en)", steam)
    data = _need(inst.data, "the game's data folder (data)", steam)
    cfg = _need(inst.cfg, "the pad configuration (ff7input.cfg)", steam)
    build = consoles.get(console).dev_build
    _need(src.nro, "the game NRO", _hint(f"build it first: {build}", "the link wrote none: run the build again"))
    shaders, misc = src.shaders, src.misc
    shader_files = sorted(n for n in os.listdir(shaders) if tag in n) if os.path.isdir(shaders) else []
    if not shader_files:
        raise StageError(f"no {set_name} in {shaders}\n  " + _hint(
            "build them first: bash tools/compile_shaders.sh (bash tools/build_shaderc.sh once before)", KIT_DAMAGED))
    template = _need(os.path.join(misc, "FFNx.toml"), "FFNx's FFNx.toml template",
                     _hint("set up external/: bash tools/setup.sh", KIT_DAMAGED))
    unknown = [l for l in languages if l not in ALL_LANGS]
    if unknown:
        raise StageError(f"unknown language {', '.join(unknown)} (known: {', '.join(ALL_LANGS)})")
    skip_langs = {f"lang-{l}" for l in ALL_LANGS if l not in languages}

    sd, seed = os.path.join(out, "sd"), os.path.join(out, "sd-seed")
    game = os.path.join(sd, *GAME_DIR.split("/"))
    sgame = os.path.join(seed, *GAME_DIR.split("/"))
    root, sroot = os.path.join(sd, "ff7-recomp-nx"), os.path.join(seed, "ff7-recomp-nx")
    c = Copier(log, copy=copy)
    for rel in SEED_PATHS:   # an older staging left seed files under sd/: ftp would push them as owned
        stale = os.path.join(sd, *rel.split("/"))
        if os.path.lexists(stale):
            os.unlink(stale)
            log(f"stage: removed {stale} from sd/ (seed-only now: sd-seed/)")
    tables = [os.path.join(misc, n) for n in sorted(os.listdir(misc))
              if n.startswith("FFNx.") and n.endswith(".toml") and n != "FFNx.toml"]
    var7h = src.var7h if src.var7h and os.path.isfile(src.var7h) else None
    if on_progress:
        c.on_file = _Progress([src.nro, exe, cfg, *(path for path, _ in tree_files(data, skip_langs)),
                               *(os.path.join(shaders, n) for n in shader_files), *tables, template,
                               *([var7h] if var7h else [])], on_progress).add
    c.file(src.nro, os.path.join(sd, *NRO_DIR.split("/"), NRO_NAME))
    c.file(exe, os.path.join(game, "ff7_en.exe"))
    c.file(cfg, os.path.join(game, "ff7input.cfg"))
    c.tree(data, os.path.join(game, "data"), skip_top=skip_langs)
    staged_shaders = os.path.join(game, "shaders")   # an earlier staging for the other console left its set here
    if os.path.isdir(staged_shaders):
        old = [n for n in os.listdir(staged_shaders) if tag not in n]
        for n in old:
            os.unlink(os.path.join(staged_shaders, n))
        if old:
            other = next(k for k in consoles.KEYS if k != console)
            log(f"stage: removed {len(old)} {consoles.get(other).shader_set} "
                f"from {staged_shaders} (not {consoles.get(console).title}'s)")
    for n in shader_files:
        c.file(os.path.join(shaders, n), os.path.join(game, "shaders", n))
    for path in tables:
        c.file(path, os.path.join(game, os.path.basename(path)))
    # M4a-R10: FFNx's pristine template (the launcher resets FFNx.toml from it), and the 7th Heaven catalogue seed
    c.file(template, os.path.join(game, "FFNx.template.toml"))
    if var7h:
        c.file(var7h, os.path.join(root, "mods", "7thHeaven.var"))
    else:
        log(f"stage: no 7thHeaven.var ({src.var7h or 'none given'}): mods/7thHeaven.var is not staged")
    # the game's save folder (C:\FF7\save): FFNx changes into it at the menu. Empty, so a sync (files only) never sends
    # it: the NRO makes it at start too (src/nx/nx_main.c).
    os.makedirs(os.path.join(game, "save"), exist_ok=True)
    for d in ("mods", "savestates", "achievements"):   # M3-R1: empty, the NRO makes them too
        os.makedirs(os.path.join(root, d), exist_ok=True)
    if test_mods:
        stage_test_mods(c, data, os.path.join(root, "mods"), profile_dir=os.path.join(sroot, "mods"))

    # seed-only files (M4a-R6)
    with open(template, encoding="utf-8") as f:
        c.write(ffnx_toml(f.read(), dev=dev, console=console).encode("utf-8"), os.path.join(sgame, "FFNx.toml"))
    lighting = os.path.join(misc, "FFNx.lighting.toml")
    if os.path.isfile(lighting):   # FFNx reads its lighting table from lighting/config.toml (GameInstall.writeLightingConfig)
        with open(lighting, "rb") as f:
            c.write(f.read(), os.path.join(sgame, "lighting", "config.toml"))
    boosters = os.path.join(sroot, "boosters.txt")
    if not os.path.exists(boosters):   # holds the player's own choices once edited
        c.write(BOOSTERS_DEFAULT, boosters)
    log(f"staged {sd} and {seed} for {console}: {c.copied} copied, {c.unchanged} unchanged, "
        f"{c.bytes / 1048576:.1f} MB in all (game folder {GAME_DIR}, NRO {NRO_DIR}/{NRO_NAME}; {len(shader_files)} "
        f"{set_name}; languages {', '.join(languages)})")
    os.makedirs(out, exist_ok=True)
    with open(marker, "w", encoding="utf-8") as f:
        f.write(f"kit: {kit_version or 'unknown'}\nconsole: {console}\n"
                f"staged: {time.strftime('%Y-%m-%dT%H:%M:%S%z')}\n")
    return StageReport(sd, seed, c.copied, c.unchanged, c.bytes, c.linked)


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


def stage_test_mods(c, data, mods, profile_dir=None):
    """mods/{DataTest, HextTest} for the M3 mod test (engine map 6.5), and profile.xml in profile_dir (default: mods;
    the seed folder when staging). Made from the install's own KERNEL.BIN at staging time; nothing here is a
    committed file."""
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
    profile = os.path.join(profile_dir or mods, "profile.xml")
    if not os.path.exists(profile):   # a profile the player wrote is theirs
        c.write(TEST_PROFILE.encode(), profile)
