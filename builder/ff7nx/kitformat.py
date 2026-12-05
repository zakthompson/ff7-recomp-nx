"""The engine kit's format: its tokens and file names, the one definition shared by the packer
(tools/nx/make_kit.py) and the builder (kit.py).

A kit is a zip (kit-switch2-<VERSION>.zip) of a folder holding:
  VERSION, NACP_VERSION   the git describe of the tree it was packed from (compiled into rt/), and the NACP's form
  LIFTVERSION             SHA-1 (16 hex) of the files under lift/: an unchanged lifter keeps the player's lift
  COMPILEVERSION          SHA-1 (16 hex) of include/, compile.args and TOOLCHAIN's gcc: what a guest object depends on
  TOOLCHAIN               JSON: gcc (its version), sha256 (devkitPro-relative path -> hash of the pinned libraries and
                          switch.specs), packages (the dkp packages a player installs)
  nacp.json               name, author, version of the NRO's NACP
  compile.args            the guest compile, one argument per line, without the compiler
  link.args               the NRO's link, one argument per line, without the linker
  rt/                     every archive and object on the link line, debug info stripped
  include/                the headers the lifted C includes (recomp32's, portable_guest.h)
  lift/                   tools/ (run_lift.py, gen_retn_table.py, gen_extents.py), pcrecomp/tools/{pe,disasm,lift},
                          config/ (*.txt, catalog.json.gz, ffnx_manifests/)
  romfs/                  the launcher's romfs (M4b-R29): borealis' resources and src/launcher/res; the builder gives it
                          to elf2nro as --romfsdir (a stub-launcher kit has none)
  sd/                     shaders/, FFNx.toml (FFNx's template), FFNx.*.toml, 7thHeaven.var, icon.jpg
  MANIFEST.sha256         written last: "<sha256>  <path>" for every other file, sorted by path
The templates' tokens stand for paths only the player's machine knows; the builder substitutes them.
"""

KIT = "@KIT@"              # the unpacked kit
GEN = "@GEN@"              # the player's lift (the folder of recomp_*.c and recomp_funcs.h)
DEVKITPRO = "@DEVKITPRO@"  # the player's devkitPro
GUEST_RSP = "@GUEST_RSP@"  # one link argument: "@<response file>" naming the guest objects
OUT = "@OUT@"              # the link's output path without its suffix (@OUT@.elf, @OUT@.map)
TOKENS = (KIT, GEN, DEVKITPRO, GUEST_RSP, OUT)

VERSION = "VERSION"
NACP_VERSION = "NACP_VERSION"
LIFTVERSION = "LIFTVERSION"
COMPILEVERSION = "COMPILEVERSION"
TOOLCHAIN = "TOOLCHAIN"
NACP_JSON = "nacp.json"
COMPILE_ARGS = "compile.args"
LINK_ARGS = "link.args"
MANIFEST = "MANIFEST.sha256"
RT = "rt"
INCLUDE = "include"
LIFT = "lift"
SD = "sd"
ROMFS = "romfs"
ZIP_NAME = "kit-switch2-{version}.zip"


class KitError(Exception):
    """A kit that cannot be made or used as it is; the message says what and why."""
