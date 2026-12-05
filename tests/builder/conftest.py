"""Builder tests: <root>/builder on sys.path, and a fake FF7 install of tiny synthetic files (no game bytes)."""
import hashlib
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "builder"))

from ff7nx import check  # noqa: E402

FAKE_EXE = b"synthetic ff7_en stand-in, not game bytes\n"


def sha1(b):
    return hashlib.sha1(b).hexdigest()


def write(path, data=b"x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def make_data(data_dir, skip=()):
    for rel in check.REQUIRED:
        if rel not in skip:
            write(os.path.join(data_dir, *rel.split("/")), b"lgp")


@pytest.fixture(autouse=True)
def fake_hashes(monkeypatch):
    """The checks' hash constants stand for the fake exe's hashes."""
    monkeypatch.setattr(check, "STEAM_102_SHA1", sha1(FAKE_EXE))
    monkeypatch.setattr(check, "TEXT_MODE_SHA1", sha1(b"text mode copy"))
    monkeypatch.setattr(check, "SHA1_2013_PREFIX", sha1(b"2013 edition exe")[:12])


@pytest.fixture
def steam_install(tmp_path):
    """A fake Steam layout; returns its root."""
    root = tmp_path / "FINAL FANTASY VII Steam Edition"
    write(str(root / "ff7" / "resources" / "ff7_1.02" / "ff7_en"), FAKE_EXE)
    make_data(str(root / "ff7" / "workingdir" / "data"))
    return root


# ---- a fake engine kit and a fake devkitPro (fakecc.py), for the pipeline's tests (Task 10) ----
import gzip  # noqa: E402
import importlib.util  # noqa: E402
import json  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FAKECC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fakecc.py")
_spec = importlib.util.spec_from_file_location("make_kit", os.path.join(ROOT, "tools", "nx", "make_kit.py"))
make_kit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(make_kit)

KIT_GCC = "16.1.0"
COMPILE_ARGS = ["-DRECOMP_STRICT_ICALL", "-I@KIT@/include", "-I@GEN@", "-isystem", "@DEVKITPRO@/libounce/include",
                "-g", "-O1", "-w", "-include", "@KIT@/include/portable_guest.h"]
LINK_ARGS = ["-g", "-specs=@DEVKITPRO@/libounce/switch.specs", "-Wl,-Map=@OUT@.map", "@KIT@/rt/nx_main.o", "-o",
             "@OUT@.elf", "@GUEST_RSP@", "-Wl,--start-group", "@KIT@/rt/libff7_core.a", "-Wl,--end-group", "-lnx"]
# the fake lift scripts: the files a lift writes, from the exe's bytes (FAKE_LIFT_LOG: their arguments and env)
FAKE_RUN_LIFT = r'''import hashlib, json, os, sys
ERROR = {error}
a = sys.argv[1:]
assert a[0] == "lift", a
exe, catalog, out = a[1], a[2], a[3]
if os.environ.get("FAKE_LIFT_LOG"):
    with open(os.environ["FAKE_LIFT_LOG"], "a") as f:
        f.write(json.dumps({{"argv": a, "PCRECOMP": os.environ.get("PCRECOMP")}}) + "\n")
with open(exe, "rb") as f:
    h = hashlib.sha1(f.read()).hexdigest()
os.makedirs(out, exist_ok=True)
with open(os.path.join(out, "recomp_funcs.h"), "w") as f:
    f.write("/* funcs */\n")
for i in range(3):
    with open(os.path.join(out, "recomp_%04d.c" % i), "w") as f:
        f.write("/* from %s %s */\nint f%d;\n" % (os.path.basename(exe), h, i))
        if ERROR and i == 1:
            f.write("#error the lifted code is refused\n")
print("[*] 3/3 lifted (0s)")
'''
FAKE_RETN = r'''import os
assert os.environ["FF7_CATALOG"] and os.environ["FF7_EXE"]
with open(os.environ["FF7_RETN_OUT"], "w") as f:
    f.write("/* retn */\n")
'''
FAKE_EXTENTS = r'''import os, sys
with open(os.path.join(sys.argv[1], "recomp_extents.c"), "w") as f:
    f.write("/* extents */\n")
'''
# what the fake lift writes: its recomp_*.c files (the compile's sources) and the rest
FAKE_LIFT_SOURCES = ["recomp_0000.c", "recomp_0001.c", "recomp_0002.c", "recomp_extents.c", "recomp_retn.c"]
FFNX_TEMPLATE = b"renderer_backend = 0\ngame_language = 0\n"


def make_fake_kit(base, gcc=KIT_GCC, lift_error=False, name="kit", compile_args=COMPILE_ARGS, link_args=LINK_ARGS,
                  extra=None):
    """A sealed kit folder (tools/nx/make_kit.py's seal) with the fake lift scripts; returns its path."""
    kit = os.path.join(str(base), name)
    files = {
        "VERSION": b"v0.0.0-test\n", "NACP_VERSION": b"test\n",
        "TOOLCHAIN": json.dumps({"gcc": gcc, "sha256": {}, "packages": ["devkitA64"]}).encode(),
        "nacp.json": json.dumps({"name": "FF7 Recomp NX", "author": "ff7-recomp-nx", "version": "test"}).encode(),
        "compile.args": ("\n".join(compile_args) + "\n").encode(),
        "link.args": ("\n".join(link_args) + "\n").encode(),
        "rt/nx_main.o": b"rt object\n", "rt/libff7_core.a": b"!<arch>\n",
        "include/portable_guest.h": b"/* guest */\n",
        "lift/tools/run_lift.py": FAKE_RUN_LIFT.format(error=lift_error).encode(),
        "lift/tools/gen_retn_table.py": FAKE_RETN.encode(),
        "lift/tools/gen_extents.py": FAKE_EXTENTS.encode(),
        "lift/pcrecomp/tools/pe/pe_analyze.py": b"# pcrecomp stand-in\n",
        "lift/config/catalog.json.gz": gzip.compress(b'{"functions": []}', mtime=0),
        "lift/config/ffnx_manifests/ffnx_manifest_l1.json": b"{}\n",
        "lift/config/ffnx_manifests/ffnx_manifest_l2.json": b"{}\n",
        "sd/shaders/FFNx.flat.vk.frag": b"FSH", "sd/FFNx.toml": FFNX_TEMPLATE, "sd/FFNx.music.toml": b"# music\n",
        "sd/7thHeaven.var": b"var\n", "sd/icon.jpg": b"\xff\xd8jpeg",
    }
    files.update(extra or {})   # e.g. {"romfs/xml/a.xml": b"<x/>"}
    for rel, data in files.items():
        write(os.path.join(kit, *rel.split("/")), data)
    make_kit.seal(kit)
    return kit


def make_fake_dkp(base, version=KIT_GCC):
    """A devkitPro whose tools are fakecc.py; the calls are logged in <dkp>/fakecc.log."""
    dkp = os.path.join(str(base), "dkp")
    log = os.path.join(dkp, "fakecc.log")
    a64, tools = os.path.join(dkp, "devkitA64", "bin"), os.path.join(dkp, "tools", "bin")
    for d, tool, name in [(a64, t, "aarch64-none-elf-" + t) for t in ("gcc", "g++", "objcopy", "strip")] + \
                         [(tools, t, t) for t in ("nacptool", "elf2nro")]:
        p = os.path.join(d, name)
        write(p, (f'#!/bin/sh\nFAKECC_VERSION="{version}" FAKECC_LOG="{log}" FAKECC_DKP="{dkp}" exec '
                  f'"{sys.executable}" "{FAKECC}" {tool} "$@"\n').encode())
        os.chmod(p, 0o755)
    return dkp


def fakecc_envs(dkp):
    """[tool, the DEVKITPRO it saw] per fakecc.py call (not -dumpfullversion)."""
    p = os.path.join(str(dkp), "fakecc.log.env")
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8") as f:
        return [json.loads(line) for line in f]


@pytest.fixture(autouse=True)
def no_devkitpro_env(monkeypatch):
    """Every test runs as a player whose shell has no $DEVKITPRO: the builder must hand its devkitPro to the tools
    (switch.specs reads it). Tests give the builder its devkitPro through main(env=...) or find_toolchain(env)."""
    monkeypatch.delenv("DEVKITPRO", raising=False)


def fakecc_calls(dkp, tool=None):
    p = os.path.join(str(dkp), "fakecc.log")
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8") as f:
        calls = [json.loads(line) for line in f]
    return [c for c in calls if tool is None or c[0] == tool]


@pytest.fixture
def kit_dir(tmp_path):
    return make_fake_kit(tmp_path)


@pytest.fixture
def dkp_dir(tmp_path):
    return make_fake_dkp(tmp_path)
