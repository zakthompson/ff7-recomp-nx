#!/usr/bin/env bash
# Build FFmpeg n9.0.2 (the version FFNx pins) for Switch 2 with devkitA64 + libounce, or (--mac) for this Mac
# so the FFmpeg movie player can be proven in the headless run. Only what FFNx needs for FF7's movies: the
# release's movies are Matroska with VP8 video and Vorbis audio (tools/build_ffmpeg_android.sh, platform map A.3);
# the component list is the Android one, so mods that replace movies still play.
# Recipe: Moonlight-Switch's Switch 2 FFmpeg (platform map A.2) with swscale enabled (FFNx links it).
# Runs under the back-burner caps (tools/caps.sh: FF7NX_JOBS jobs, background QoS). Run it alone.
# Output: build/ffmpeg-switch2/{include,lib} (static libraries), or build/ffmpeg-mac with --mac.
# The source is shallow-cloned once to external/deps/ffmpeg (shared with tools/build_ffmpeg_android.sh; git-ignored).
# usage: bash tools/build_ffmpeg_switch2.sh [--mac]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/caps.sh"
TARGET=switch2
case "${1:-}" in
  "") ;;
  --mac) TARGET=mac ;;
  *) echo "usage: $0 [--mac]" >&2; exit 64 ;;
esac
SRC="$ROOT/external/deps/ffmpeg"
OUT="$ROOT/build/ffmpeg-$TARGET"
JOBS="${FF7NX_JOBS:-3}"

[ -d "$SRC" ] || git -c advice.detachedHead=false clone -q --depth 1 -b n9.0.2 https://github.com/FFmpeg/FFmpeg.git "$SRC"
mkdir -p "$OUT/build"

COMPONENTS=(
  --disable-programs --disable-doc --disable-debug --disable-avdevice --disable-avfilter --disable-network
  --disable-autodetect --disable-everything
  --enable-avcodec --enable-avformat --enable-avutil --enable-swscale --enable-swresample
  --enable-protocol=file
  --enable-demuxer=matroska,ogg,avi,mov,mp3,wav
  --enable-decoder=vp8,vp9,vorbis,opus,h264,mpeg4,aac,mp3,pcm_s16le,adpcm_ms
  --enable-parser=vp8,vp9,vorbis,opus,h264,mpeg4video,aac,mpegaudio
)
if [ "$TARGET" = switch2 ]; then
  export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
  LO="$DEVKITPRO/libounce"
  TCB="$DEVKITPRO/devkitA64/bin/aarch64-none-elf-"
  [ -f "$LO/switch.specs" ] && [ -x "${TCB}gcc" ] || { echo "error: devkitA64 + libounce not found under $DEVKITPRO" >&2; exit 1; }
  CPU="$(sed -n 's/^SWITCH2_CPU[[:space:]]*:=[[:space:]]*//p' "$LO/switch2_cpu.mk")"   # -mcpu=cortex-a78c+crypto
  FLAGS="$CPU -mtp=soft -ftls-model=local-exec -fPIE"
  # the build-time generators (libswscale/aarch64/ops_asmgen) run on the Mac
  HOSTCC="$(command -v clang)"
  CONFIGURE=(--prefix="$OUT" --target-os=none --arch=aarch64 --enable-cross-compile --cross-prefix="$TCB"
    --host-cc="$HOSTCC" --pkg-config=false
    --extra-cflags="-O2 -D__SWITCH__ -D__SWITCH2__ $FLAGS -isystem $LO/include"
    --extra-ldflags="-specs=$LO/switch.specs $FLAGS -L$LO/lib" --extra-libs=-lnx
    --enable-static --disable-shared --enable-pic --enable-neon --enable-pthreads "${COMPONENTS[@]}")
else
  CONFIGURE=(--prefix="$OUT" --pkg-config=false --enable-static --disable-shared --enable-pic "${COMPONENTS[@]}")
fi
cd "$OUT/build"
"$SRC/configure" "${CONFIGURE[@]}" > "$OUT/configure.log" 2>&1 || { tail -30 "$OUT/configure.log"; exit 1; }
# FFmpeg compiles its configure line into the libraries (avcodec_configuration()): keep this machine's folders out of them.
sed -i.bak 's|^#define FFMPEG_CONFIGURATION .*|#define FFMPEG_CONFIGURATION "FF7Recomp tools/build_ffmpeg_switch2.sh"|' config.h && rm -f config.h.bak
echo "configured ($TARGET); building with $JOBS jobs"
make -j"$JOBS" > "$OUT/make.log" 2>&1 || { tail -30 "$OUT/make.log"; exit 1; }
make install > "$OUT/install.log" 2>&1 || { tail -30 "$OUT/install.log"; exit 1; }
ls -la "$OUT/lib"
if [ "$TARGET" = switch2 ]; then
  NM="$DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm"
  for s in ff_vp8_decoder ff_vorbis_decoder ff_matroska_demuxer; do
    "$NM" "$OUT"/lib/libav*.a 2>/dev/null | grep -E " [DR] $s\$" || { echo "error: $s is not in the kit" >&2; exit 1; }
  done
fi
