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


# ---- a fake engine kit (format 2) and a fake LLVM (fakecc.py), for the pipeline's tests ----
import gzip  # noqa: E402
import importlib.util  # noqa: E402
import json  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FAKECC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fakecc.py")
NRO_DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "nro")
_spec = importlib.util.spec_from_file_location("make_kit", os.path.join(ROOT, "tools", "nx", "make_kit.py"))
make_kit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(make_kit)

KIT_LLVM = "23.1.5"
COMPILE_ARGS = ["--target=aarch64-none-elf", "-nostdlibinc", "-DRECOMP_STRICT_ICALL", "-I@KIT@/include", "-I@GEN@",
                "-isystem", "@KIT@/include/newlib", "-g", "-O1", "-w", "-include", "@KIT@/include/portable_guest.h"]
FINAL_ARGS = ["-X", "-T", "@KIT@/link/switch.ld", "-pie", "--gc-sections", "--undefined=main", "-Map=@OUT@.map", "-o",
              "@OUT@.elf", "@KIT@/link/module_name.o", "@KIT@/link/runtime.o", "@GUEST_RSP@"]
WRAPPED = ["exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create"]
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


def make_fake_kit(base, llvm=KIT_LLVM, lift_error=False, name="kit", compile_args=COMPILE_ARGS, final_args=FINAL_ARGS,
                  romfs=True, version="v0.0.0-test", runtime=b"runtime block\n", format1=False, extra=None):
    """A sealed kit folder (tools/nx/make_kit.py's seal) with the fake lift scripts; returns its path. format1: the
    devkitPro builder's layout instead (no FORMAT; TOOLCHAIN's gcc, link.args, rt/)."""
    kit = os.path.join(str(base), name)
    files = {
        "VERSION": f"{version}\n".encode(), "NACP_VERSION": b"test\n",
        "nacp.json": json.dumps({"name": "FF7 Recomp NX", "author": "ff7-recomp-nx", "version": "test"}).encode(),
        "compile.args": ("\n".join(compile_args) + "\n").encode(),
        "include/portable_guest.h": b"/* guest */\n", "include/newlib/stdio.h": b"/* newlib */\n",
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
    if format1:
        files.update({"TOOLCHAIN": json.dumps({"gcc": "16.1.0", "sha256": {}, "packages": ["devkitA64"]}).encode(),
                      "link.args": b"-specs=@DEVKITPRO@/libounce/switch.specs\n-o\n@OUT@.elf\n@GUEST_RSP@\n",
                      "rt/libff7_core.a": b"!<arch>\n"})
    else:
        files.update({"FORMAT": b"2\n", "TOOLCHAIN": json.dumps({"llvm": llvm, "target": "aarch64-none-elf"}).encode(),
                      "link/final.args": ("\n".join(final_args) + "\n").encode(), "link/runtime.o": runtime,
                      "link/module_name.o": b"module name\n", "link/switch.ld": b"/* script */\n",
                      "link/WRAPPED": ("\n".join(WRAPPED) + "\n").encode(),
                      "nro/ff7-recomp-nx.nacp": b"NACP".ljust(0x4000, b"\0")})
        if romfs:
            files["nro/romfs.bin"] = b"romfs image\n"
    files.update(extra or {})
    for rel, data in files.items():
        write(os.path.join(kit, *rel.split("/")), data)
    if format1:   # seal reads TOOLCHAIN's llvm: a format-1 kit gets its manifest only
        lines = [f"{make_kit._sha256_file(os.path.join(kit, r))}  {r}\n" for r in make_kit._tree(kit)]
        with open(os.path.join(kit, "MANIFEST.sha256"), "w", encoding="utf-8") as f:
            f.writelines(lines)
    else:
        make_kit.seal(kit)
    return kit


def make_fake_llvm(base, version=KIT_LLVM, name="llvm", ld_flavour="lld"):
    """An LLVM folder whose clang and ld.lld are fakecc.py (bin/, lib/clang/<major>/include/); the calls are logged
    in <llvm>/fakecc.log. Returns its path."""
    llvm = os.path.join(str(base), name)
    log = os.path.join(llvm, "fakecc.log")
    for tool in ("clang", "ld.lld"):
        p = os.path.join(llvm, "bin", tool)
        write(p, (f'#!/bin/sh\nFAKECC_VERSION="{version}" FAKECC_LD_FLAVOUR="{ld_flavour}" FAKECC_LOG="{log}" exec '
                  f'"{sys.executable}" "{FAKECC}" {tool} "$@"\n').encode())
        os.chmod(p, 0o755)
    write(os.path.join(llvm, "lib", "clang", version.split(".")[0], "include", "stddef.h"), b"/* clang */\n")
    return llvm


def fakecc_calls(llvm, tool=None):
    """[tool, args...] per fakecc.py call but the --version probes (ld.lld.rsp: the objects ld.lld read from its
    response file)."""
    p = os.path.join(str(llvm), "fakecc.log")
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8") as f:
        calls = [json.loads(line) for line in f]
    return [c for c in calls if (tool is None or c[0] == tool) and c[1:] != ["--version"]]


@pytest.fixture(autouse=True)
def no_toolchain_env(monkeypatch):
    """Every test runs as a player whose shell has neither $DEVKITPRO nor $FF7NX_LLVM: the builder needs no devkitPro,
    and tests give it its LLVM through --llvm or main(env=...)/find_toolchain(env)."""
    monkeypatch.delenv("DEVKITPRO", raising=False)
    monkeypatch.delenv("FF7NX_LLVM", raising=False)


@pytest.fixture
def kit_dir(tmp_path):
    return make_fake_kit(tmp_path)


@pytest.fixture
def llvm_dir(tmp_path):
    return make_fake_llvm(tmp_path)
