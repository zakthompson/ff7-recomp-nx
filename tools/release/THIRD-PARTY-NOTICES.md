# Third-party notices

ff7-recomp-nx is free software under the GNU General Public License, version 3 (`LICENSE`). The exact source of this
release is the repository at its tag:

    https://github.com/zakthompson/ff7-recomp-nx/tree/nx-v<version>

where `<version>` is the one in this package's name (`ff7-recomp-nx-<version>-<os>.zip`) and in its kits'
(`kit/kit-switch1-<version>.zip` and `kit/kit-switch2-<version>.zip`). There, `tools/setup.sh` and
`tools/fetch_deps.sh` pin the exact versions of everything below, `tools/nx/build_kit.sh --console switch1|switch2`
builds each console's engine kit, and `builder/ff7nx-builder.spec` builds the builder app.

The sources of the third-party code built into the engine kit (FFNx, Highly Experimental, borealis and FFmpeg, at the
commits this release pins) and of the app's window (Qt and PySide6), one archive each, are on the release's page, beside
the packages:

    https://github.com/zakthompson/ff7-recomp-nx/releases/tag/nx-v<version>
    ff7-recomp-nx-<version>-third-party-sources.tar.gz

A package (`ff7-recomp-nx-<version>-<os>.zip`) holds two kinds of third-party code, and the full text of every licence
named here ships with it:

- **The builder app**, which runs on your PC: the window (`ff7-recomp-nx`), the builder it starts (`ff7nx-builder`),
  what the two load, and `llvm/`. The texts are in the package's `licenses/` folder, and LLVM's in `llvm/LICENSE.TXT`.
- **The engine kits**, one per console: `kit/kit-switch1-<version>.zip` (Switch 1) and
  `kit/kit-switch2-<version>.zip` (Switch 2). The kit for your console becomes the game's NRO on it: the builder
  links it with the game code it compiles from your own copy of FF7. Each kit's `licenses/` folder holds the texts
  of what that kit carries: open the kit zip to read them. Its `link/runtime.o` is the engine's code, linked from the
  components marked *(runtime)* below. Its `nro/romfs.bin` holds the launcher's resources, and its `lift/` and
  `include/` folders hold pcrecomp's lifter and headers. Both kits carry the components under "The engine kit"; each
  carries its own console's section too ("The Switch 2 kit only", "The Switch 1 kit only").

"package" below is the folder this file is in. On Windows and Linux that is `files/`, which also holds everything the
two programs load. On macOS it is `ff7-recomp-nx.app/Contents/Resources` (in the Finder: right-click the app, "Show
Package Contents"), and most of what the programs load is beside it, in `Contents/Frameworks`.

The package holds no part of the game. Each entry gives the licence, the version, where the source is, and where the
licence text is.

## The builder app

### LLVM (clang, lld)

- Licence: Apache-2.0 WITH LLVM-exception
- Version: 23.1.5, the official release's binaries (`tools/release/llvm.json`), unmodified: `bin/clang`, `bin/ld.lld`
  and clang's built-in headers
- Source: <https://github.com/llvm/llvm-project/releases/tag/llvmorg-23.1.5>
- Text: package `llvm/LICENSE.TXT`

### Python

- Licence: PSF-2.0 (the Python Software Foundation License)
- Version: CPython 3.12 as actions/setup-python installs it on the release runners, frozen into the app by PyInstaller
  (the interpreter and the standard library)
- Source: <https://www.python.org/downloads/source/>, <https://github.com/python/cpython/tree/3.12>
- Text: package `licenses/python/LICENSE`, and `licenses/python/license.rst` for the software Python incorporates
  (OpenSSL, expat, libffi, zlib, libmpdec and others)
- The interpreter's build bundles native libraries as well, which the package carries as each platform's build has
  them:
  - OpenSSL (Apache-2.0), libffi (MIT), zlib (zlib), expat (MIT) and mpdecimal (BSD-2-Clause): see `license.rst`
  - bzip2 (bzip2 licence, <https://sourceware.org/bzip2/>): package `licenses/bzip2/LICENSE`
  - XZ Utils' liblzma (0BSD, <https://tukaani.org/xz/>) and SQLite (public domain, <https://sqlite.org/>)
  - on Windows, Microsoft's Visual C++ runtime (`VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`) and Universal C Runtime
    (`ucrtbase.dll` and the `api-ms-win-*.dll` forwarders), redistributed as Python's Windows build does, under
    Microsoft's redistribution terms
  - on Linux, libuuid from util-linux (BSD-3-Clause, <https://github.com/util-linux/util-linux>): package
    `licenses/libuuid/COPYING`

### PyInstaller's bootloader

- Licence: GPL-2.0-or-later with the PyInstaller bootloader exception
- Version: PyInstaller 6.22.3 (the `ff7-recomp-nx` and `ff7nx-builder` executables are its bootloader)
- Source: <https://github.com/pyinstaller/pyinstaller/tree/v6.22.3>
- Text: package `licenses/pyinstaller/COPYING.txt`

### capstone

- Licence: BSD-3-Clause (and the LLVM licence of the tables capstone derives from LLVM)
- Version: 5.0.7 (the Python bindings and their native library, `libcapstone`)
- Source: <https://github.com/capstone-engine/capstone/tree/5.0.7>
- Text: package `licenses/capstone/LICENSE.TXT` and `licenses/capstone/LICENSE_LLVM.TXT`

### pefile

- Licence: MIT
- Version: 2024.8.26
- Source: <https://github.com/erocarrera/pefile/tree/v2024.8.26>
- Text: package `licenses/pefile/LICENSE`

### Qt

- Licence: LGPL-3.0-only (Qt is offered under other licences too; this is the one used here)
- Version: 6.8.3, unmodified, from the `PySide6-Essentials` 6.8.3 wheel: Qt Core, Qt GUI and Qt Widgets, on macOS and
  Linux Qt D-Bus, on Linux also Qt OpenGL and Qt Wayland's client libraries, and the plugins for the system's windows
  and look and, on Linux, for dead keys and input methods. `tools/release/qt_parts.py` is the list
- Source: <https://download.qt.io/archive/qt/6.8/6.8.3/submodules/> (qtbase, and qtwayland for Linux), and the release's
  source archive
- Text: package `licenses/qt/LGPL-3.0-only.txt`, and `licenses/qt/GPL-3.0-only.txt`, which it refers to
- Third-party code in these libraries (FreeType, HarfBuzz, PCRE2, zlib, libpng and others): package
  `licenses/qt/THIRD-PARTY.txt`

**You may replace the Qt and PySide6 libraries with your own build.** They are separate files, which the app loads when
it starts:

- Windows: `files\PySide6\` (`Qt6Core.dll` and the others, and `plugins\`) and `files\shiboken6\`
- Linux: `files/PySide6/` (the libraries in `Qt/lib/`, the plugins in `Qt/plugins/`) and `files/shiboken6/`
- macOS: `ff7-recomp-nx.app/Contents/Frameworks/PySide6/` (the same two folders) and `Contents/Frameworks/shiboken6/`.
  macOS doesn't start an app that was changed after it was signed. Sign yours again; no Apple account is needed:
  `codesign --force --deep --sign - ff7-recomp-nx.app`

A build that works has the same version (6.8) and the same interface as the one it replaces. You may also examine the app
in order to debug your changes to these libraries, by any means that takes.

### PySide6 and Shiboken

- Licence: LGPL-3.0-only (as with Qt)
- Version: 6.8.3, unmodified, the `PySide6-Essentials` and `shiboken6` wheels: Qt's Python bindings
- Source: <https://download.qt.io/official_releases/QtForPython/pyside6/PySide6-6.8.3-src/>, and the release's source
  archive
- Text: package `licenses/pyside6/LGPL-3.0-only.txt`; parts of Shiboken come from Python 3.7: package
  `licenses/pyside6/PSF-3.7.0.txt`
- On Windows the wheels also hold Microsoft's Visual C++ runtime (`MSVCP140.dll` and others), redistributed under
  Microsoft's terms as Python's is

### certifi

- Licence: MPL-2.0
- Version: 2026.11.20, unmodified: Mozilla's list of certificate authorities, for the app's connection to GitHub (the
  update check)
- Source: <https://github.com/certifi/python-certifi/tree/2026.11.20>; the list itself is a text file in the package,
  `certifi/cacert.pem`
- Text: package `licenses/certifi/LICENSE`

### Linux only: ICU, libxcb and libxkbcommon

The window's libraries on Linux. The rest of what it needs (GTK, D-Bus, fontconfig, OpenGL and others) is your system's
and isn't in the package.

- ICU 73.2 (from the PySide6 wheel): Unicode-DFS-2016, <https://icu.unicode.org/>. Text: package `licenses/icu/LICENSE`
- libxcb and the xcb-util libraries: MIT and X11-style licences, <https://xcb.freedesktop.org/>. Texts: package
  `licenses/xcb/libxcb.txt`, `licenses/xcb/xcb-util.txt`, `licenses/xcb/xcb-util-cursor.txt`,
  `licenses/xcb/xcb-util-image.txt`, `licenses/xcb/xcb-util-keysyms.txt`, `licenses/xcb/xcb-util-renderutil.txt` and
  `licenses/xcb/xcb-util-wm.txt`
- libxkbcommon: MIT and X11-style licences, <https://xkbcommon.org/>. Text: package `licenses/libxkbcommon/LICENSE`

## The engine kit

Both kits carry everything in this section.

### ff7-recomp-nx

- Licence: GPL-3.0
- This fork's engine, launcher and platform code *(runtime)*, from ff7-recomp-android
  (<https://github.com/bhuiyah/ff7-recomp-android>)
- Text: kit `licenses/ff7-recomp-nx/LICENSE`

### The Moonlight-Switch keyboard

- Licence: GPL-3.0
- The launcher's on-screen keyboard (`src/launcher/ui/nx_text_keyboard.*`) is adapted from Moonlight-Switch's
  `keyboard_view` *(runtime)*
- Source: the adapted keyboard's own source is in this repository at the release's tag (above); the original is
  <https://github.com/XITRIX/Moonlight-Switch>
- Text: kit `licenses/ff7-recomp-nx/LICENSE` (the same GPL-3.0 text)

### devkitPro's newlib (with libsysbase)

- Licence: newlib's collection of BSD-style and other permissive licences
- Version: devkitA64's newlib 4.6.0 (devkita64-newlib 4.6.0.20260123): libc, libm and devkitPro's libsysbase
  *(runtime)*, and the C headers in the kit's `include/newlib/`
- Source: <https://github.com/devkitPro/newlib>, from <https://sourceware.org/newlib/>
- Text: kit `licenses/newlib/COPYING.NEWLIB` (upstream's, from
  <https://sourceware.org/git/?p=newlib-cygwin.git;a=blob_plain;f=COPYING.NEWLIB;hb=refs/tags/newlib-4.6.0>:
  devkitA64 ships none)
- `link/runtime.o` holds a few of devkitPro's build-machine paths from newlib's own `__FILE__` strings.

### libstdc++ and libgcc

- Licence: GPL-3.0 with the GCC Runtime Library Exception 3.1
- Version: devkitA64's GCC 16.1.0 *(runtime)*
- Source: <https://github.com/devkitPro/buildscripts>, from <https://gcc.gnu.org/> (GCC 16.1.0)
- Text: kit `licenses/gcc/COPYING3` and `licenses/gcc/COPYING.RUNTIME`
  (<https://github.com/gcc-mirror/gcc/tree/releases/gcc-16.1.0>)

### zlib and minizip

- Licence: zlib
- Version: switch-zlib 1.3.1 (libz, and minizip from zlib's `contrib/`) *(runtime)*
- Source: <https://github.com/madler/zlib/tree/v1.3.1>
- Text: kit `licenses/zlib/LICENSE`

### curl

- Licence: curl (MIT-style)
- Version: switch-curl 7.69.1 (libcurl) *(runtime)*
- Source: <https://github.com/curl/curl/tree/curl-7_69_1>, as devkitPro's switch-curl package builds it
- Text: kit `licenses/curl/COPYING` (upstream's, <https://github.com/curl/curl/blob/curl-7_69_1/COPYING>: the
  portlib ships none)

### FFmpeg

- Licence: LGPL-2.1-or-later (built without `--enable-gpl` or any nonfree part)
- Version: n9.0.2: libavcodec, libavformat, libavutil, libswscale and libswresample *(runtime)*, built once per
  console by `tools/build_ffmpeg_nx.sh` (its configure line names every option): `--switch1` for the Switch 1 kit
  (libnx, the Cortex-A57's flags) and `--switch2` for the Switch 2 kit (libounce, the Cortex-A78C's)
- Source: <https://github.com/FFmpeg/FFmpeg/tree/n9.0.2>
- Text: kit `licenses/ffmpeg/COPYING.LGPLv2.1` and `licenses/ffmpeg/LICENSE.md`
- **Relinking with your own FFmpeg.** The game's NRO is linked on your PC: the builder runs ld.lld on the kit's
  `link/runtime.o` (FFmpeg's object code is in it) and the game objects it compiled. To use a modified FFmpeg:
  1. check out this repository at the release's tag (above) and run `tools/setup.sh`; put your modified FFmpeg
     source at `external/deps/ffmpeg`, and build it for your console (its configure line):
     - Switch 1: `bash tools/build_ffmpeg_nx.sh --switch1`, into `build/ffmpeg-switch1`;
     - Switch 2: `bash tools/build_ffmpeg_nx.sh --switch2`, into `build/ffmpeg-switch2`.

     The kit build needs devkitPro (devkitA64, and the console's system library and portlibs: the sections below)
     and the shaders (`tools/compile_shaders.sh`);
  2. make that console's kit: `bash tools/nx/build_kit.sh --console switch1` or
     `bash tools/nx/build_kit.sh --console switch2`. Its `link/runtime.o` then holds your FFmpeg;
  3. run the builder with `--kit` and that kit: it links the NRO with your FFmpeg.

  All of ff7-recomp-nx's own source is public (GPL-3.0), so the whole work can be rebuilt from source too.

### borealis

- Licence: Apache-2.0
- Version: 6bd27895d190bf9ae1f34b9fc9da367c195f4edf, the commit Moonlight-Switch runs, with this repo's
  `patches/borealis` *(runtime)*
- Source: <https://github.com/zakthompson/borealis>, from <https://github.com/natinusala/borealis>
- Text: kit `licenses/borealis/LICENSE` and `licenses/borealis/NOTICE`
- Its Material Icons font is in `nro/romfs.bin`: Apache-2.0, <https://github.com/google/material-design-icons>,
  kit `licenses/material-icons/LICENSE.txt`.

The libraries borealis vendors (`library/lib/extern`, at the same commit) *(runtime)*:

- yoga (MIT, <https://github.com/facebook/yoga>): kit `licenses/yoga/LICENSE`
- fmt 12.1.0 (MIT, <https://github.com/fmtlib/fmt>): kit `licenses/fmt/LICENSE`
- tinyxml2 (zlib, <https://github.com/leethomason/tinyxml2>): kit `licenses/tinyxml2/LICENSE.txt` (its source
  header)
- nanovg and fontstash (zlib, <https://github.com/memononen/nanovg>): kit `licenses/nanovg/LICENSE`
- switch-libpulsar (MIT, <https://github.com/p-sam/switch-libpulsar>): kit `licenses/libpulsar/LICENSE.md`
- libretro-common (MIT-style, <https://github.com/libretro/libretro-common>): kit `licenses/libretro-common/LICENSE.txt`
  (its source header)
- tweeny (MIT, <https://github.com/mobius3/tweeny>): kit `licenses/tweeny/LICENSE`
- stb_image and stb_truetype (MIT or public domain, <https://github.com/nothings/stb>): kit `licenses/stb/LICENSE`

borealis draws through its nanovg renderer for the console: Vulkan on Switch 2 and deko3d on Switch 1 (each kit's
own section).

### bgfx, bx, bimg and astcenc

- Licence: BSD-2-Clause (bgfx, bx, bimg) and Apache-2.0 (astc-encoder)
- Version: julianxhokaxhiu's forks FFNx uses: bgfx 1f93b90898dcc492587b617b397e2d2285dcd0ec, bx
  c99974204c15405b69647d5097af1102e6210c91, bimg 671fe06dd7012a1ab85aa931019ed16112909756, with this repo's
  `patches/bgfx` and `patches/bx` *(runtime)*
- Source: <https://github.com/julianxhokaxhiu/bgfx>, <https://github.com/julianxhokaxhiu/bx>,
  <https://github.com/julianxhokaxhiu/bimg>, from <https://github.com/bkaradzic/bgfx>
- Text: kit `licenses/bgfx/LICENSE`, `licenses/bx/LICENSE`, `licenses/bimg/LICENSE` and
  `licenses/astc-encoder/LICENSE.txt`

The image decoders bimg vendors (`3rdparty/`) *(runtime)*:

- miniz (MIT, <https://github.com/richgel999/miniz>): kit `licenses/miniz/LICENSE`
- tinyexr (BSD-3-Clause, <https://github.com/syoyo/tinyexr>): kit `licenses/tinyexr/LICENSE`
- lodepng (zlib, <https://github.com/lvandeve/lodepng>): kit `licenses/lodepng/LICENSE`
- simplewebp (BSD-3-Clause, <https://github.com/MikuAuahDark/simplewebp>): kit `licenses/simplewebp/LICENSE.md`
- nanosvg (zlib, <https://github.com/memononen/nanosvg>): kit `licenses/nanosvg/LICENSE`
- stb_image (MIT or public domain): kit `licenses/stb/LICENSE`

SPIRV-Cross, from bgfx's `3rdparty/` (Apache-2.0, <https://github.com/KhronosGroup/SPIRV-Cross>) *(runtime)*: kit
`licenses/spirv-cross/LICENSE`.

### FFNx and its vendored libraries

- Licence: GPL-3.0
- Version: FFNx 0adf0b32, with this repo's `patches/ffnx` (`libffnx`, its resources and its shaders in the kit's
  `sd/`) *(runtime)*
- Source: <https://github.com/julianxhokaxhiu/FFNx>
- Text: kit `licenses/ffnx/COPYING.TXT`

The libraries FFNx builds with, at the commits `tools/fetch_deps.sh` pins *(runtime)*:

- Dear ImGui 1.92.9 (MIT, <https://github.com/ocornut/imgui>): kit `licenses/imgui/LICENSE.txt`
- libpng 1.6.59 (PNG Reference Library License v2, <https://github.com/pnggroup/libpng>): kit `licenses/libpng/LICENSE`
- xxHash 0.8.3 (BSD-2-Clause, <https://github.com/Cyan4973/xxHash>): kit `licenses/xxhash/LICENSE`
- pugixml (MIT, <https://github.com/zeux/pugixml>): kit `licenses/pugixml/LICENSE.md`
- toml++ 3.4.0 (MIT, <https://github.com/marzer/tomlplusplus>): kit `licenses/tomlplusplus/LICENSE`
- cgltf 1.15 (MIT, <https://github.com/jkuhlmann/cgltf>): kit `licenses/cgltf/LICENSE`
- CMakeRC (MIT, <https://github.com/vector-of-bool/cmrc>): kit `licenses/cmrc/LICENSE.txt`
- SoLoud (zlib, <https://github.com/julianxhokaxhiu/soloud>): kit `licenses/soloud/LICENSE`
- vgmstream r2117 (ISC-style, <https://github.com/vgmstream/vgmstream>): kit `licenses/vgmstream/COPYING`
- libogg 1.3.5 and libvorbis 1.3.7 (BSD-3-Clause, <https://github.com/xiph/ogg>, <https://github.com/xiph/vorbis>):
  kit `licenses/ogg/COPYING` and `licenses/vorbis/COPYING`
- openpsf (MIT, <https://github.com/julianxhokaxhiu/openpsf>): kit `licenses/openpsf/LICENSE`
- psflib (MIT, <https://github.com/julianxhokaxhiu/psflib>): kit `licenses/psflib/LICENSE`
- Highly Experimental (GPL-3.0, <https://github.com/julianxhokaxhiu/highly_experimental>): kit
  `licenses/highly_experimental/LICENSE.TXT`

### rcheevos

- Licence: MIT
- Version: v12.5.0 *(runtime)*
- Source: <https://github.com/RetroAchievements/rcheevos/tree/v12.5.0>
- Text: kit `licenses/rcheevos/LICENSE`

### LZMA SDK

- Licence: public domain
- Version: 7-Zip 24.09's C sources: the launcher's .7z reader and the LZMA decoders *(runtime)*
- Source: <https://github.com/ip7z/7zip/tree/24.09/C>, <https://www.7-zip.org/sdk.html>
- Text: kit `licenses/lzma-sdk/LICENSE.txt`

### pcrecomp

- Licence: MIT
- Version: 35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7, with this repo's `patches/pcrecomp`: the lifter (the kit's
  `lift/pcrecomp/`), the runtime headers (`include/`) and its Win32 runtime *(runtime)*
- Source: <https://github.com/sp00nznet/pcrecomp>
- Text: kit `licenses/pcrecomp/LICENSE`

### 7th Heaven

- Licence: MS-PL
- Version: 4.6.1: `7thHeaven.var` only (the kit's `sd/`, staged with the mods)
- Source: <https://github.com/tsunamods-codes/7th-Heaven>
- Text: kit `licenses/7th-heaven/LICENSE.txt`

## The Switch 2 kit only

`kit/kit-switch2-<version>.zip` carries these as well as the common ones above.

### libounce (with libnx and mimalloc)

- Licence: ISC (libounce, libnx) and MIT (mimalloc)
- Version: libounce 20261127 *(runtime)*
- Source: devkitPro's libounce package (`dkp-pacman -S libounce`), from libnx (<https://github.com/switchbrew/libnx>)
  and mimalloc (<https://github.com/microsoft/mimalloc>)
- Text: kit `licenses/libounce/libounce-ISC.txt`, `licenses/libounce/libnx-ISC.txt` and
  `licenses/libounce/mimalloc-MIT.txt`

### libvulkan (OunceVK, the portlib)

- Licence: MIT (Mesa's NVK and the code OunceVK adds), with the licences Mesa's `mesa-license.rst` lists, and zlib
- Version: ouncevk 20261123.1 *(runtime)*
- Source: devkitPro's ouncevk package (`dkp-pacman -S ouncevk`), from Mesa (<https://gitlab.freedesktop.org/mesa/mesa>)
- Text: kit `licenses/ouncevk/README.md`, `licenses/ouncevk/mesa-license.rst` and `licenses/ouncevk/zlib-license.txt`

### SDL3

- Licence: zlib
- Version: SDL 3.4, the XITRIX fork borealis uses (cca2894a6791954a1bbe5a5b502c6b6322535c58) *(runtime)*
- Source: <https://github.com/XITRIX/SDL>, from <https://github.com/libsdl-org/SDL>
- Text: kit `licenses/sdl3/LICENSE.txt`

### nanovg_vulkan

- Licence: zlib
- Version: 0f7110feafa1f293580eb134e5ff7a9368021ac2, as borealis vendors it (`library/lib/extern/nanovg-vulkan`, at
  borealis' commit in "The engine kit"): borealis' Vulkan renderer for nanovg *(runtime)*
- Source: <https://github.com/SubiyaCryolite/nanovg_vulkan>
- Text: kit `licenses/nanovg-vulkan/LICENSE.txt`

## The Switch 1 kit only

`kit/kit-switch1-<version>.zip` carries these as well as the common ones above. devkitPro's packages of the first four
ship no licence text, so the kit carries each project's own, from its repository at the packaged version.

### libnx

- Licence: ISC
- Version: libnx 4.12.0 (devkitPro's libnx package) *(runtime)*: the Switch 1 kit's system library, whose
  `switch.ld` the kit's `link/switch.ld` is derived from
- Source: <https://github.com/switchbrew/libnx/tree/v4.12.0>
- Text: kit `licenses/libnx/LICENSE.md` (<https://github.com/switchbrew/libnx/blob/v4.12.0/LICENSE.md>)

### Mesa (libEGL, libGLESv2, libglapi)

- Licence: MIT (core Mesa, Gallium and its nouveau driver), with the licences Mesa's `license.html` lists for its other
  components
- Version: switch-mesa 20.1.0 (devkitPro's package: Mesa 20.1.0-rc3 with devkitPro's Switch patch) *(runtime)*: bgfx's
  OpenGL ES on the Switch 1
- Source: <https://gitlab.freedesktop.org/mesa/mesa/-/tree/mesa-20.1.0-rc3>, as devkitPro's switch-mesa package builds
  it (<https://github.com/devkitPro/pacman-packages/tree/master/switch/mesa> holds its patch)
- Text: kit `licenses/mesa/license.html` (Mesa's `docs/license.html`,
  <https://gitlab.freedesktop.org/mesa/mesa/-/blob/mesa-20.1.0-rc3/docs/license.html>)

### libdrm_nouveau

- Licence: MIT
- Version: switch-libdrm_nouveau 1.0.1 *(runtime)*: Mesa's interface to the Switch's GPU driver. One file of it,
  `source/nouveau.c`, is a copy changed by this project (deleted buffers are kept and used again):
  `src/nx/libdrm_nouveau/` in the source repository, with the notice kept and each change marked
- Source: <https://github.com/devkitPro/libdrm_nouveau/tree/v1.0.1>
- Text: kit `licenses/libdrm/COPYING` (the project ships no licence file: the MIT notices of its source headers,
  `source/nouveau.c`, `source/libdrm_lists.h` and `include/nouveau_drm.h`, quoted verbatim)

### deko3d

- Licence: zlib
- Version: deko3d 0.5.0 (devkitPro's deko3d package) *(runtime)*: the graphics API the Switch 1 launcher draws through
- Source: <https://github.com/devkitPro/deko3d/tree/v0.5.0>
- Text: kit `licenses/deko3d/LICENSE` (<https://github.com/devkitPro/deko3d/blob/v0.5.0/LICENSE>)

### borealis' deko3d renderer and the deko3d sample framework

- Licence: zlib
- Version: as borealis vendors them (`library/lib/extern/nanovg/deko3d`, at borealis' commit in "The engine kit"):
  borealis' deko3d renderer for nanovg and the deko3d sample framework it carries (`CMemPool`, `CShader`,
  `CIntrusiveTree`) *(runtime)*. The renderer's shaders, compiled by devkitPro's `uam` when the kit is built, are in
  `nro/romfs.bin` (`shaders/*.dksh`).
- Source: <https://github.com/Adubbz/nanovg-deko3d> (the renderer) and
  <https://github.com/switchbrew/switch-examples/tree/master/graphics/deko3d> (the sample framework)
- Text: kit `licenses/nanovg-deko3d/LICENSE` (the framework's, as borealis vendors it)
