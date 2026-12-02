#!/usr/bin/env bash
# Build bgfx's shaderc (Windows host tool) from FFNx's bgfx fork, the way FFNx's vcpkg port
# does: GENie vs2022 --with-tools, then MSBuild of shaderc.vcxproj (Release|x64).
# Needs Visual Studio 2022 Build Tools (C++). Output: external/bgfx/.build/win64_vs2022/bin/shadercRelease.exe
# On macOS: GENie gmake + make instead (output .build/osx-arm64/bin/shadercRelease).
# usage: bash tools/build_shaderc.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
cd "$ROOT/external/bgfx"
if [ "$(uname -s)" = Darwin ]; then
  # macOS (arm64): GENie gmake + make; output .build/osx-arm64/bin/shadercRelease
  ../bx/tools/bin/darwin/genie --with-tools --gcc=osx-arm64 gmake > /dev/null
  make -C .build/projects/gmake-osx-arm64 shaderc config=release -j"$(sysctl -n hw.ncpu)" > .build/shaderc_build.log 2>&1 \
    || { grep -E 'error' .build/shaderc_build.log | head -20; exit 1; }
  ls -la .build/osx-arm64/bin/shadercRelease
  exit 0
fi
MSB="${MSBUILD:?Visual Studio 2022 (Build Tools, C++) not found: set MSBUILD to its MSBuild.exe}"
../bx/tools/bin/windows/genie.exe --with-tools vs2022 > /dev/null
# bx is built with /WX; MSVC 17.x warns C4505 on bx::crtReportHook. A host tool, so not fatal.
sed -i 's|<TreatWarningAsError>true</TreatWarningAsError>|<TreatWarningAsError>false</TreatWarningAsError>|' .build/projects/vs2022/*.vcxproj
"$MSB" .build/projects/vs2022/shaderc.vcxproj -p:Configuration=Release -p:Platform=x64 -m -v:m -nologo > .build/shaderc_build.log 2>&1 \
  || { grep -E ' error ' .build/shaderc_build.log | head -20; exit 1; }
ls -la .build/win64_vs2022/bin/shadercRelease.exe
