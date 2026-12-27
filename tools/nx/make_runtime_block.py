#!/usr/bin/env python3
"""Build the kit's runtime block: everything the game NRO links except the game, as one relocatable object, with the
arguments, linker script and module name object the player's ld.lld link needs (spec section 6.2).

usage: make_runtime_block.py <build_dir> <out_dir> [--undefs PATH] [--console switch1|switch2]

build_dir is the console's kit build (build/nx-kit or build/nx1-kit, FF7_NO_GUEST). Its game NRO link (`ninja -t
commands ff7-recomp-nx.elf`, read as tools/nx/make_kit.py reads it) is run through devkitA64's g++ with -### to get the
real ld argv, with the system library's switch.specs applied (libounce's on Switch 2, libnx's on Switch 1:
make_kit.KIT_CONSOLES' syslib). From it this writes <out_dir>/:
  runtime.o       `aarch64-none-elf-ld -r` of the crt objects, the engine, launcher and FFNx objects and archives,
                  libounce or libnx, the portlibs, libstdc++, libgcc and newlib, in today's link order. The six wraps, the
                  --require-defined=s and --allow-multiple-definition apply here, once. The game objects' external
                  undefined symbols (--undefs, default tools/nx/guest_undefs.txt) and the linker script's ENTRY are
                  each a -u, so the archives give exactly the members today's link takes (the game objects sit before
                  the archives on today's line; the one library before them, -lpthread, defines nothing).
                  --unique=* keeps every input section its own section, so the final --gc-sections sees the same
                  pieces GNU ld's did. Debug info is left out (--strip-debug), as make_kit has always stripped rt/.
                  Checked: it defines each wrapped name and its __wrap_, and leaves no __real_ of one undefined;
                  and no C++ class in it has its table in two sizes (vtable_sizes.py, on runtime.map).
  runtime.map     the -r link's map (which archive member came in for which symbol); it names this machine's paths, so
                  make_kit.py leaves it in the build folder and never ships it
  module_name.o   the .nx-module-name section devkitPro ld's --nx-module-name writes (neither lld nor Arm's ld has
                  that option)
  switch.ld       the system library's switch.ld (the link's -T, refused unless it is $DEVKITPRO/<syslib>/switch.ld),
                  changed only where ld.lld refuses it or lays it out unlike GNU ld (SCRIPT_CHANGES; each change
                  commented). libnx's and libounce's scripts are identical today, so the changes apply to both.
  final.args      the final link without the linker, one argument per line, tokens @KIT@ @OUT@ @GUEST_RSP@ only:
                  the final-only flags of today's link (-pie, --gc-sections, -z ..., --build-id, ...), no --wrap
                  (lld would wrap __wrap_exit's own call to the real exit), --spare-dynamic-tags=0 dropped (no lld
                  equivalent: Task 3 compares the DT_ tags), each --require-defined=<sym> as --undefined=<sym> (lld
                  has no --require-defined; runtime.o defines each), then module_name.o, runtime.o and the guest
                  objects
  WRAPPED         the six wrapped names, one per line (the builder refuses game objects that reference one)
Exit codes: 0 written; 1 a refusal or a failed step (one line; the half-made <out_dir>.tmp.d is removed).
"""
import argparse
import importlib.util
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import time
from dataclasses import dataclass, field

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "builder"))
from ff7nx import kitformat as kf  # noqa: E402
from ff7nx.kitformat import KitError  # noqa: E402


def _import(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


make_kit = _import("make_kit")
guest_undefs = _import("guest_undefs")
vtable_sizes = _import("vtable_sizes")

ELF = make_kit.ELF
MODULE_NAME = os.path.splitext(ELF)[0]   # what --nx-module-name takes from the output name ff7-recomp-nx.elf
WRAPPED = guest_undefs.WRAPPED
UNDEFS_TXT = os.path.join(HERE, "guest_undefs.txt")
LINK = kf.KIT + "/" + kf.LINK_DIR   # the block's folder in the kit
OUT_FILES = ("runtime.o", "runtime.map", "module_name.o", "switch.ld", "final.args", "WRAPPED")
GUEST_RSP_NAME = "guest.rsp"   # the builder's response file of guest objects (builder/ff7nx/link.py)

# ---- which ld options go where ----
# Each option of today's ld line is classified; one this table does not know is refused (it must be placed by hand).
REL_ONLY = ("-EL", "--start-group", "--end-group")              # the inputs' grouping, the byte order
REL_ONLY_PREFIX = ("-m", "--sysroot=", "-L", "--wrap=")          # the emulation, library search, the six wraps
BOTH = ("-X", "--allow-multiple-definition")
BOTH_PREFIX = ("--require-defined=",)   # at -r: pulls its member, checked defined; at the end: a GC root (--undefined=)
FINAL_ONLY = ("-pie", "--no-dynamic-linker", "--gc-sections")
FINAL_ONLY_PREFIX = ("--build-id",)
FINAL_ONLY_VALUED = ("-z",)
DROPPED = ("--nx-module-name",)                                  # module_name.o instead
DROPPED_PREFIX = ("--spare-dynamic-tags", "-plugin-opt")         # no lld equivalent; the LTO plugin (no LTO inputs)
DROPPED_VALUED = ("-plugin",)
# -T (the script: the derived switch.ld at the end), -o and -Map= (the outputs) are replaced in both.


def log(msg):
    print("make_runtime_block: " + msg, flush=True)


def _tokens(ld_argv):
    """(kind, option or input, value or None) for each argument after argv[0]. kind: rel, both, final, dropped, input,
    script, out, map."""
    a, i, out = ld_argv[1:], 0, []
    while i < len(a):
        x = a[i]
        i += 1
        if x in ("-T", "-o") + FINAL_ONLY_VALUED + DROPPED_VALUED:
            if i >= len(a):
                raise KitError(f"the ld line ends in {x} without its value")
            v = a[i]
            i += 1
            kind = {"-T": "script", "-o": "out"}.get(x, "final" if x in FINAL_ONLY_VALUED else "dropped")
            out.append((kind, x, v))
        elif x.startswith("-Map="):
            out.append(("map", x, None))
        elif x.startswith("-l") or not x.startswith("-"):
            out.append(("input", x, None))
        elif x in REL_ONLY or x.startswith(REL_ONLY_PREFIX):
            out.append(("rel", x, None))
        elif x in BOTH or x.startswith(BOTH_PREFIX):
            out.append(("both", x, None))
        elif x in FINAL_ONLY or x.startswith(FINAL_ONLY_PREFIX):
            out.append(("final", x, None))
        elif x in DROPPED or x.startswith(DROPPED_PREFIX):
            out.append(("dropped", x, None))
        else:
            raise KitError(f"unknown ld option {x}: decide whether it belongs at the -r step, the final link or "
                           "neither (tools/nx/make_runtime_block.py's table)")
    return out


def collect2_argv(text):
    """The arguments (without collect2 itself) of the collect2 line in a gcc driver's -### output."""
    for line in text.splitlines():
        try:
            argv = shlex.split(line)
        except ValueError:
            continue
        if argv and os.path.basename(argv[0]) == "collect2":
            return argv[1:]
    raise KitError("no collect2 line in the driver's -### output")


def driver_ld_argv(gxx_cmd, env, cwd=None):
    """The real ld argv of a g++ link: the driver run with -### (switch.specs applied), the guest objects' slot
    (@GUEST_RSP@, or the builder's @.../guest.rsp) removed; argv[0] is devkitA64's ld beside the g++."""
    gxx = gxx_cmd[0]
    if not gxx.endswith("g++"):
        raise KitError(f"expected a g++ driver, got {gxx}")
    args = []
    for a in gxx_cmd[1:]:
        if a == kf.GUEST_RSP or (a.startswith("@") and os.path.basename(a[1:]) == GUEST_RSP_NAME):
            continue
        if a.startswith("@"):
            raise KitError(f"the link reads a response file {a}: only the driver's own arguments are read")
        args.append(a)
    r = subprocess.run([gxx] + args + ["-###"], capture_output=True, text=True, env=env, cwd=cwd)
    if r.returncode != 0:
        raise KitError(f"{gxx} -### failed: {r.stderr.strip()[-500:]}")
    return [gxx[:-len("g++")] + "ld"] + collect2_argv(r.stderr)


def wrapped_names(ld_argv):
    return [x[len("--wrap="):] for _, x, _ in _tokens(ld_argv) if x.startswith("--wrap=")]


def script_path(ld_argv):
    paths = [v for k, _, v in _tokens(ld_argv) if k == "script"]
    if len(paths) != 1:
        raise KitError(f"expected one -T linker script in the ld line, found {len(paths)}")
    return paths[0]


def relocatable_argv(ld_argv, undefs, out, map_out):
    """The -r link: ld_argv's inputs in order, with the options that belong to the -r step (the wraps, the
    --require-defined=s, --allow-multiple-definition, the library path), one -u per undefs name before the first
    input, and none of the final link's (-T, -pie, --gc-sections, -z, --build-id, ...)."""
    head = [ld_argv[0], "-r", "--unique=*", "--strip-debug", "-o", out, "-Map=" + map_out]
    body, us = [], [a for u in undefs for a in ("-u", u)]
    for kind, x, _ in _tokens(ld_argv):
        if kind == "input" and us:
            body += us
            us = []
        if kind in ("rel", "both", "input"):
            body.append(x)
    if us:
        raise KitError("the ld line names no input")
    return head + body


def final_args(ld_argv):
    """The final ld.lld link (without the linker): the final-only options in ld_argv's order, the derived script, each
    --require-defined=<sym> as --undefined=<sym>, --allow-multiple-definition, the outputs, then module_name.o,
    runtime.o and the guest objects. No --wrap (applied at the -r step), no library, no machine path."""
    out = []
    for kind, x, v in _tokens(ld_argv):
        if kind == "script":
            out += ["-T", LINK + "/switch.ld"]
        elif x.startswith("--require-defined="):
            # ld.lld has no --require-defined; GNU ld documents it as --undefined plus a check that the symbol is
            # defined, which the -r step made (runtime.o defines each). --undefined= is a GC root in both linkers.
            out.append("--undefined=" + x[len("--require-defined="):])
        elif kind in ("final", "both"):
            out += [x] if v is None else [x, v]
    out += ["-Map=" + kf.OUT + ".map", "-o", kf.OUT + ".elf",
            LINK + "/module_name.o", LINK + "/runtime.o", kf.GUEST_RSP]
    if [a for a in out if "wrap" in a]:
        raise KitError("a --wrap reached the final link")
    return make_kit._no_raw_paths(out, kf.FORMAT2_TOKENS)


# ---- the module name ----

def module_name_bytes(name):
    """--nx-module-name's section for an output named <name>.<ext> (devkitPro ld takes the output file's name without
    its last extension: ff7-recomp-nx.elf -> ff7-recomp-nx): u32 0, u32 the name's length, the name, a NUL."""
    raw = name.encode("utf-8")
    return struct.pack("<II", 0, len(raw)) + raw + b"\0"


def module_name_object(name, out, as_tool):
    """Assemble out, holding only a .nx-module-name section (SHF_ALLOC, 16-aligned as ld makes it) with
    module_name_bytes(name). The final link names the module by this object, whatever its output file is called."""
    body = ", ".join(f"0x{b:02x}" for b in module_name_bytes(name))
    src = out + ".s"
    with open(src, "w", encoding="ascii", newline="\n") as f:
        f.write('\t.section ".nx-module-name", "a", %progbits\n\t.balign 16\n\t.byte ' + body + "\n")
    try:
        r = subprocess.run([as_tool, "-o", out, src], capture_output=True, text=True)
        if r.returncode != 0:
            raise KitError(f"{as_tool} failed on the module name: {r.stderr.strip()}")
    finally:
        os.remove(src)


# ---- the linker script ----

# (the text in the system library's switch.ld, what replaces it, why): only what ld.lld refuses or lays out unlike GNU
# ld. libnx's switch.ld (Switch 1) and libounce's (Switch 2) are byte-identical today; a change in either one is a
# refusal (derive_linker_script), so a divergence is looked at, not carried over.
SCRIPT_CHANGES = (
    (".relr.dyn : { *(.relr.*) }", ".relr.dyn : { *(.relr.dyn) }",
     ".relr.dyn takes .relr.dyn only, not .relr.*: ld.lld makes its own .relr.auth.dyn (SHT_AARCH64_AUTH_RELR, empty "
     "without pointer authentication) and refuses to put it in a SHT_RELR section (\"section type mismatch\"). No input "
     "object has a .relr.* section; GNU ld's .relr.dyn is its own too."),
    ("\tdyn    PT_DYNAMIC;\n", "\tdyn    PT_DYNAMIC;\n\ttls    PT_TLS;\n",
     "a PT_TLS program header (tls): ld.lld refuses an STT_TLS symbol without one (\"has an STT_TLS symbol but "
     "doesn't have a PT_TLS segment\") and takes its thread-pointer offsets from it. GNU ld takes them from .tdata, "
     "where tls begins, so the offsets are the same; the NRO packs only the three PT_LOADs."),
    ("\t\t*(.tdata .tdata.* .gnu.linkonce.td.*)\n\t\t. = ALIGN(8);\n\t} :data\n",
     "\t\t*(.tdata .tdata.* .gnu.linkonce.td.*)\n\t\t. = ALIGN(8);\n\t} :data :tls\n",
     ".tdata is in tls as well as data."),
    ("\t\t*(.tcommon)\n\t\t. = ALIGN(8);\n\t} :data\n",
     "\t\t*(.tcommon)\n\t\t. = ALIGN(8);\n\t} :data :tls\n",
     ".tbss is in tls as well as data (it takes no room in data)."),
    ("\t.main.tls ALIGN(MAX(ALIGNOF(.tdata),ALIGNOF(.tbss))) :\n",
     "\t.main.tls ALIGN(MAX(ALIGNOF(.tdata),ALIGNOF(.tbss))) (NOLOAD) :\n",
     ".main.tls is NOLOAD: it holds only `. +=` (the main thread's TLS room). GNU ld makes it NOBITS; ld.lld makes it "
     "PROGBITS, which puts .bss (45 MB of zeros) into the file and the NRO's data segment. NOLOAD is NOBITS in both."),
)


def derive_linker_script(src, dst, syslib="libounce"):
    """dst: src (syslib's switch.ld: libounce's or libnx's) with SCRIPT_CHANGES applied, under a comment naming each. A
    change whose text is not in src exactly once is refused: the script changed, and the derivation must be looked at
    again."""
    with open(src, encoding="utf-8") as f:
        text = f.read()
    notes = []
    for old, new, why in SCRIPT_CHANGES:
        if "*/" in why:
            raise KitError("a SCRIPT_CHANGES reason would end the derived script's comment")
        if text.count(old) != 1:
            raise KitError(f"{src}: expected {old!r} once ({syslib}'s switch.ld changed: check SCRIPT_CHANGES)")
        text = text.replace(old, new)
        notes.append(f" * - {why}")
    head = [f"/* Derived from {syslib}'s switch.ld by tools/nx/make_runtime_block.py for the player's ld.lld link.",
            " * Changes:" if notes else f" * Unchanged: ld.lld takes {syslib}'s script as it is."] + notes + [" */", ""]
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(head) + text)


def expected_script(devkitpro, console=None):
    """The link script the console's link must use: $DEVKITPRO/<syslib>/switch.ld (libnx's on switch1, libounce's on
    switch2; make_kit.KIT_CONSOLES)."""
    return os.path.join(devkitpro, make_kit.KIT_CONSOLES[console or make_kit.consoles.DEFAULT].syslib, "switch.ld")


def check_script(script, devkitpro, console=None):
    """KitError unless script is the console's (expected_script)."""
    want = expected_script(devkitpro, console)
    if os.path.normpath(script) != os.path.normpath(want):
        syslib = os.path.basename(os.path.dirname(want))
        raise KitError(f"the link's script is {script}, not {syslib}'s switch.ld ({want}): a "
                       f"{console or make_kit.consoles.DEFAULT} kit links with its own system library's script")


def script_entry(path):
    with open(path, encoding="utf-8") as f:
        m = re.search(r"\bENTRY\s*\(\s*([A-Za-z_.$][\w.$]*)\s*\)", f.read())
    if not m:
        raise KitError(f"{path} names no ENTRY")
    return m.group(1)


def read_undefs(path):
    with open(path, encoding="utf-8") as f:
        names = [n.strip() for n in f if n.strip()]
    if not names:
        raise KitError(f"{path} is empty")
    bad = [n for n in names if n in WRAPPED]
    if bad:
        raise KitError(f"{path} holds {', '.join(bad)}: a wrapped name (the final link passes no --wrap)")
    return names


# ---- the block ----

@dataclass
class BlockReport:
    out_dir: str
    sizes: dict = field(default_factory=dict)   # file name -> bytes
    undefs: list = field(default_factory=list)  # the -u names (the ENTRY first)
    wrapped: list = field(default_factory=list)
    final_args: list = field(default_factory=list)
    seconds: float = 0.0                        # the -r link's


def check_block_symbols(nm, path):
    """KitError unless the block at path defines each wrapped name and its __wrap_ (the wraps resolve), and leaves no
    __real_<name> undefined (an undefined one means the wrap did not take effect at the -r step: the final link has no
    --wrap to rename it)."""
    def names(*opts):
        r = subprocess.run([nm, *opts, path], capture_output=True, text=True)
        if r.returncode != 0:
            raise KitError(f"nm {os.path.basename(path)} failed: {r.stderr.strip()}")
        return {line.split()[-1] for line in r.stdout.splitlines() if line.strip()}
    defined = names("--defined-only", "--extern-only")
    missing = [n for w in WRAPPED for n in (w, "__wrap_" + w) if n not in defined]
    if missing:
        raise KitError(f"{os.path.basename(path)} does not define {', '.join(missing)}: the wraps would not resolve")
    real = sorted(n for n in names("--undefined-only") if n in {"__real_" + w for w in WRAPPED})
    if real:
        raise KitError(f"{os.path.basename(path)} leaves {', '.join(real)} undefined: the wrap did not take effect at "
                       "the -r step")


def check_tables(nm, map_path, build_dir):
    """KitError if the block's link (its map, run in build_dir) took two versions of one C++ class (vtable_sizes.py)."""
    try:
        bad, read = vtable_sizes.check(map_path, build_dir, nm)
    except (OSError, RuntimeError) as e:
        raise KitError(f"the classes' tables cannot be checked: {e}")
    if bad:
        raise KitError("two versions of one C++ class are in the program (its table has two sizes): " + " | ".join(bad))
    log(f"{read}: one size each")


def _tool(devkitpro, name):
    p = os.path.join(devkitpro, "devkitA64", "bin", "aarch64-none-elf-" + name)
    if not os.path.isfile(p):
        raise KitError(f"{p} not found (install devkitA64; set DEVKITPRO)")
    return p


def make_block(build_dir, out_dir, undefs_path=UNDEFS_TXT, *, devkitpro=None, console=None):
    """Write out_dir/{runtime.o, runtime.map, module_name.o, switch.ld, final.args, WRAPPED} from the console's kit build
    build_dir (staged in <out_dir>.tmp.d, renamed over out_dir when complete). console: switch1 or switch2 (default).
    KitError on any refusal."""
    devkitpro = devkitpro or os.environ.get("DEVKITPRO", "/opt/devkitpro")
    console = console or make_kit.consoles.DEFAULT
    syslib = make_kit.KIT_CONSOLES[console].syslib
    build_dir = os.path.abspath(build_dir)
    out_dir = os.path.abspath(out_dir)
    as_tool, nm = _tool(devkitpro, "as"), _tool(devkitpro, "nm")
    env = dict(os.environ, DEVKITPRO=devkitpro)
    link_line = next((c for c in make_kit._ninja_commands(build_dir) if f" -o {ELF} " in c), None)
    if link_line is None:
        raise KitError(f"no link of {ELF} in {build_dir}")
    ld_argv = driver_ld_argv(make_kit._command(link_line), env, cwd=build_dir)
    if not os.path.isfile(ld_argv[0]):
        raise KitError(f"{ld_argv[0]} not found (devkitA64's ld, beside its g++)")
    wrapped = wrapped_names(ld_argv)
    if sorted(wrapped) != sorted(WRAPPED):
        raise KitError(f"the link wraps {wrapped}, not the six {list(WRAPPED)} (console exit-path safety: a new "
                       "--wrap is reviewed by hand)")
    script = script_path(ld_argv)
    check_script(script, devkitpro, console)
    undefs = [script_entry(script)] + read_undefs(undefs_path)
    fa = final_args(ld_argv)

    stage = out_dir.rstrip(os.sep) + ".tmp.d"
    if os.path.isdir(stage):
        shutil.rmtree(stage)
    os.makedirs(stage)
    try:
        j = lambda n: os.path.join(stage, n)   # noqa: E731
        argv = relocatable_argv(ld_argv, undefs, j("runtime.o"), j("runtime.map"))
        log(f"ld -r: {len(_tokens(ld_argv))} ld arguments, {len(undefs)} -u ({undefs[0]} and the game's "
            f"{len(undefs) - 1}), --wrap={','.join(wrapped)}")
        t0 = time.monotonic()
        r = subprocess.run(argv, capture_output=True, text=True, env=env, cwd=build_dir)
        seconds = time.monotonic() - t0
        if r.returncode != 0:
            raise KitError(f"ld -r failed: {r.stderr.strip()[-2000:]}")
        for w in r.stderr.strip().splitlines():
            log("ld -r: " + w)
        check_block_symbols(nm, j("runtime.o"))
        check_tables(nm, j("runtime.map"), build_dir)
        module_name_object(MODULE_NAME, j("module_name.o"), as_tool)
        derive_linker_script(script, j("switch.ld"), syslib)
        make_kit._write(j("final.args"), "\n".join(fa) + "\n")
        make_kit._write(j("WRAPPED"), "\n".join(wrapped) + "\n")
        if os.path.isdir(out_dir):
            shutil.rmtree(out_dir)
        os.replace(stage, out_dir)
    except BaseException:
        shutil.rmtree(stage, ignore_errors=True)
        raise
    rep = BlockReport(out_dir, {n: os.path.getsize(os.path.join(out_dir, n)) for n in OUT_FILES}, undefs, wrapped,
                      fa, seconds)
    log(f"{console} ({syslib}'s switch.specs and switch.ld): runtime.o {rep.sizes['runtime.o']} bytes ({seconds:.0f} s), "
        f"final.args {len(fa)} arguments: {out_dir}")
    return rep


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("build_dir", help="the kit build (build/nx-kit or build/nx1-kit: configured with -DFF7NX_KIT=ON, "
                                      "built)")
    ap.add_argument("out_dir", help="where the block's files go (replaced)")
    ap.add_argument("--undefs", default=UNDEFS_TXT, help="the game objects' external undefined symbols "
                                                         "(default: tools/nx/guest_undefs.txt)")
    ap.add_argument("--console", choices=make_kit.consoles.KEYS, default=make_kit.consoles.DEFAULT,
                    help="the console build_dir was built for (its system library's specs and script)")
    a = ap.parse_args(argv)
    try:
        make_block(a.build_dir, a.out_dir, a.undefs, console=a.console)
    except make_kit.PACK_ERRORS as e:
        print(f"make_runtime_block: {make_kit._why(e)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
