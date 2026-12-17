#!/usr/bin/env bash
# Build FFmpeg for Switch 2 (build/ffmpeg-switch2), or with --mac for this Mac (build/ffmpeg-mac):
# tools/build_ffmpeg_nx.sh --switch2 | --mac (its header has the details; --switch1 is Switch 1's).
# usage: bash tools/build_ffmpeg_switch2.sh [--mac]
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
case "${1:-}" in
  "") exec bash "$ROOT/tools/build_ffmpeg_nx.sh" --switch2 ;;
  --mac) exec bash "$ROOT/tools/build_ffmpeg_nx.sh" --mac ;;
  *) echo "usage: $0 [--mac]" >&2; exit 64 ;;
esac
