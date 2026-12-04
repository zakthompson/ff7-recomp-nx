# tools/env.sh: where the build tools are, for every tools/*.sh script (source it).
# Everything can be overridden from the environment; the defaults are the standard install
# locations on Windows (Git Bash paths). (Upstream's Android SDK, NDK and JDK settings are not in
# this fork: the Android app lives upstream.)
#
#   LLVM_DIR          LLVM for Windows (clang.exe), for host tools (default: Program Files\LLVM)
#   MSBUILD           Visual Studio 2022 MSBuild (default: found with vswhere)

# Back-burner caps on the Mac (FF7NX_JOBS, FF7NX_FOREGROUND): see tools/caps.sh.
. "$(dirname "${BASH_SOURCE[0]:-$0}")/caps.sh"

# Nintendo Switch port host (macOS): no cygpath, no .exe, system clang, the venv's python.
case "$(uname -s)" in Darwin) FF7_NX=1 ;; esac
export FF7_NX="${FF7_NX:-}"
FF7_NX_STORE="${FF7_NX_STORE:-/Volumes/Overflow/ff7-recomp-nx}"

_ff7_unix() { if command -v cygpath >/dev/null 2>&1; then cygpath -u "$1"; else printf '%s' "$1"; fi; }

LLVM_DIR="$(_ff7_unix "${LLVM_DIR:-/c/Program Files/LLVM}")"
HOST_CC="$LLVM_DIR/bin/clang.exe"
HOST_CXX="$LLVM_DIR/bin/clang++.exe"
if [ -n "$FF7_NX" ]; then
  HOST_CC="${HOST_CC_OVERRIDE:-clang}"; HOST_CXX="${HOST_CXX_OVERRIDE:-clang++}"
  PY="$FF7_NX_STORE/venv/bin/python3"; [ -x "$PY" ] || PY="$(command -v python3)"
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
