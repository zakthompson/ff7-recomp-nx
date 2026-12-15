# tools/env.sh: where the build tools are, for every tools/*.sh script (source it).
# Everything can be overridden from the environment; the defaults are the standard install
# locations on Windows (Git Bash paths). (Upstream's Android SDK, NDK and JDK settings are not in
# this fork: the Android app lives upstream.)
#
#   LLVM_DIR          LLVM for Windows (clang.exe), for host tools (default: Program Files\LLVM)
#   MSBUILD           Visual Studio 2022 MSBuild (default: found with vswhere)
#
# The Switch port's machine settings have no defaults in the tracked tree: they come from the environment, or from
# tools/env.local.sh (gitignored; copy tools/env.local.sh.example), sourced here when present:
#   FF7_NX_STORE      the folder the big outputs live in (tools/nx_workspace.sh; $PY is its venv's python)
#   FF7_INSTALL       the FF7 Steam install (nx_check --full, tools/nx/builder_e2e.sh)
#   FF7NX_CONSOLE     the console's FTP server, HOST:PORT (tools/nx/ftp.py, tools/nx/stage_sd.py push)
# For FF7_NX_STORE, FF7_INSTALL and FF7NX_CONSOLE, a non-empty value already in the environment wins over the file's.
# Anything else the file sets (the caps, FF7NX_JOBS and the like) replaces the environment's value.

_ff7_local="$(dirname "${BASH_SOURCE[0]:-$0}")/env.local.sh"
if [ -f "$_ff7_local" ]; then
  _ff7_keep_store="${FF7_NX_STORE:-}" _ff7_keep_install="${FF7_INSTALL:-}" _ff7_keep_console="${FF7NX_CONSOLE:-}"
  . "$_ff7_local"
  [ -n "$_ff7_keep_store" ] && FF7_NX_STORE="$_ff7_keep_store"
  [ -n "$_ff7_keep_install" ] && FF7_INSTALL="$_ff7_keep_install"
  [ -n "$_ff7_keep_console" ] && FF7NX_CONSOLE="$_ff7_keep_console"
  unset _ff7_keep_store _ff7_keep_install _ff7_keep_console
fi
unset _ff7_local
[ -n "${FF7_NX_STORE:-}" ] && export FF7_NX_STORE
[ -n "${FF7_INSTALL:-}" ] && export FF7_INSTALL
[ -n "${FF7NX_CONSOLE:-}" ] && export FF7NX_CONSOLE

# Back-burner caps on the Mac (FF7NX_JOBS, FF7NX_FOREGROUND): see tools/caps.sh.
. "$(dirname "${BASH_SOURCE[0]:-$0}")/caps.sh"

# Nintendo Switch port host (macOS): no cygpath, no .exe, system clang, the venv's python.
case "$(uname -s)" in Darwin) FF7_NX=1 ;; esac
export FF7_NX="${FF7_NX:-}"

_ff7_unix() { if command -v cygpath >/dev/null 2>&1; then cygpath -u "$1"; else printf '%s' "$1"; fi; }

LLVM_DIR="$(_ff7_unix "${LLVM_DIR:-/c/Program Files/LLVM}")"
HOST_CC="$LLVM_DIR/bin/clang.exe"
HOST_CXX="$LLVM_DIR/bin/clang++.exe"
if [ -n "$FF7_NX" ]; then
  HOST_CC="${HOST_CC_OVERRIDE:-clang}"; HOST_CXX="${HOST_CXX_OVERRIDE:-clang++}"
  PY="${FF7_NX_STORE:+$FF7_NX_STORE/venv/bin/python3}"; [ -n "$PY" ] && [ -x "$PY" ] || PY="$(command -v python3)"
  export PY
fi

if [ -z "${MSBUILD:-}" ]; then
  _vswhere="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
  if [ -x "$_vswhere" ]; then
    _vs="$("$_vswhere" -latest -products '*' -requires Microsoft.Component.MSBuild -property installationPath 2>/dev/null | tr -d '\r')"
    [ -n "$_vs" ] && MSBUILD="$(_ff7_unix "$_vs")/MSBuild/Current/Bin/amd64/MSBuild.exe"
  fi
fi

export LLVM_DIR HOST_CC HOST_CXX MSBUILD

# Source paths baked into binaries (__FILE__ in asserts and traces) name the build machine's
# folders: map the repo root to a neutral name in what is shipped. tools/nx/build_kit.sh passes it
# to the engine kit's build (src/nx FF7NX_PREFIX_MAP); tools/nx/kit_gate.py refuses a kit that
# still holds the root or $HOME. -fmacro-prefix-map is implied by -ffile-prefix-map in GCC and
# clang; it is spelled out for __FILE__'s sake.
_ff7_m() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s' "$1"; fi; }
_ff7_root="$(_ff7_m "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/.." && pwd)")"
FF7_PREFIX_MAP="-ffile-prefix-map=$_ff7_root=ff7recomp -fmacro-prefix-map=$_ff7_root=ff7recomp"
unset _ff7_root
