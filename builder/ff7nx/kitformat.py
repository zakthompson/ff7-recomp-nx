"""The engine kit's format: its tokens and file names, the one definition shared by the packer
(tools/nx/make_kit.py) and the builder (kit.py).

A kit is a zip (kit-<console>-<VERSION>.zip: kit-switch1-... or kit-switch2-..., zip_name) of a folder holding (format 2:
the player's PC needs no devkitPro):
  FORMAT                  "2"
  CONSOLE                 the console the kit's runtime is built for, "switch1" or "switch2" (consoles.KEYS; S1b): its
                          system library (libnx or libounce), compile.args' CPU, the link script and the shader set
  VERSION, NACP_VERSION   the git describe of the tree it was packed from (compiled into the runtime), and the NACP's form
  LIFTVERSION             SHA-1 (16 hex) of the files under lift/: an unchanged lifter keeps the player's lift
  COMPILEVERSION          SHA-1 (16 hex) of include/, compile.args and TOOLCHAIN's llvm: what a guest object depends on
  TOOLCHAIN               JSON: {"llvm": "23.1.5", "target": "aarch64-none-elf"}, the clang the release bundles
  nacp.json               name, author, version of the NRO's NACP (kept beside the prebuilt one)
  compile.args            the guest compile for clang, one argument per line, without the compiler; tokens @KIT@ @GEN@
                          only (no -mtp=soft, no devkitPro include: newlib's C headers from include/newlib)
  link/                   the runtime block (tools/nx/make_runtime_block.py): everything the game NRO links but the game
    final.args            the ld.lld link, one argument per line, without the linker; tokens @KIT@ @OUT@ @GUEST_RSP@ only
    runtime.o             `ld -r` of the engine, launcher, FFNx, libnx or libounce, the portlibs, libstdc++, libgcc,
                          newlib, crt
    module_name.o         the .nx-module-name section
    switch.ld             the console's linker script (libnx's or libounce's), changed only where ld.lld needs it
    WRAPPED               the names wrapped at the -r step (the builder refuses game objects referencing one)
  nro/ff7-recomp-nx.nacp  the NACP (nacptool, at kit time)
  nro/romfs.bin           the launcher's romfs image (build_romfs, at kit time; always there in a Switch 1
                          kit, absent in a Switch 2 kit with the stub launcher)
  include/                the headers the lifted C includes (recomp32's, portable_guest.h), and include/newlib/:
                          devkitA64's aarch64-none-elf/include, C headers only (no c++/)
  licenses/               the licence texts of what runtime.o and include/newlib hold (Task 14 lists them; until then
                          licenses/TODO-Task14 marks the list unfinished, and a --release kit is refused)
  lift/                   tools/ (run_lift.py, gen_retn_table.py, gen_extents.py), pcrecomp/tools/{pe,disasm,lift},
                          config/ (*.txt, catalog.json.gz, ffnx_manifests/)
  sd/                     shaders/ (the console's set: *.gles.* or *.vk.*), FFNx.toml (FFNx's template), FFNx.*.toml,
                          7thHeaven.var, icon.jpg
  MANIFEST.sha256         written last: "<sha256>  <path>" for every other file, sorted by path
The templates' tokens stand for paths only the player's machine knows; the builder substitutes them.

Format 1 (the devkitPro builder's: no FORMAT; link.args, rt/, romfs/) is refused by this builder (kit.py says so).
"""

KIT = "@KIT@"              # the unpacked kit
GEN = "@GEN@"              # the player's lift (the folder of recomp_*.c and recomp_funcs.h)
GUEST_RSP = "@GUEST_RSP@"  # one link argument: "@<response file>" naming the guest objects
OUT = "@OUT@"              # the link's output path without its suffix (@OUT@.elf, @OUT@.map)
FORMAT2_TOKENS = (KIT, GEN, GUEST_RSP, OUT)   # every token a kit may hold
# Not a kit token: the packer's (tools/nx/make_kit.py) name for devkitPro's folder in the link line it harvests at
# kit time, before the runtime block replaces it. A kit holding it is the devkitPro builder's (format 1): kit.py
# and the gate refuse it.
DEVKITPRO = "@DEVKITPRO@"

FORMAT = "FORMAT"
KIT_FORMAT = "2"
CONSOLE = "CONSOLE"
VERSION = "VERSION"
NACP_VERSION = "NACP_VERSION"
LIFTVERSION = "LIFTVERSION"
COMPILEVERSION = "COMPILEVERSION"
TOOLCHAIN = "TOOLCHAIN"
NACP_JSON = "nacp.json"
COMPILE_ARGS = "compile.args"
LINK_DIR = "link"
FINAL_ARGS = "link/final.args"
RUNTIME_O = "link/runtime.o"
MODULE_NAME_O = "link/module_name.o"
LINKER_SCRIPT = "link/switch.ld"
WRAPPED = "link/WRAPPED"
NRO_NACP = "nro/ff7-recomp-nx.nacp"
NRO_ROMFS = "nro/romfs.bin"
LICENSES = "licenses"
MANIFEST = "MANIFEST.sha256"
INCLUDE = "include"
LIFT = "lift"
SD = "sd"
ZIP_NAME = "kit-{console}-{version}.zip"


class KitError(Exception):
    """A kit that cannot be made or used as it is; the message says what and why."""


def zip_name(console: str, version: str) -> str:
    """The kit zip's name for a console (consoles.KEYS) and VERSION; KitError for an unknown console."""
    from .consoles import KEYS
    if console not in KEYS:
        raise KitError(f"unknown console {console!r} (known: {', '.join(KEYS)})")
    return ZIP_NAME.format(console=console, version=version)
