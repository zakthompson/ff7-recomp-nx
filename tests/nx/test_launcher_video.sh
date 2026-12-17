#!/usr/bin/env bash
# The borealis launcher draws through the console's own video stack (S1b Task 3, D1): on Switch 1 deko3d, with
# nanovg's three shaders compiled to romfs:/shaders/*.dksh (cmake/borealis.cmake, ff7nx_launcher_romfs; borealis'
# dk_renderer.cpp loads them at its start), and no SDL3; on Switch 2 SDL3 for the window and borealis' Vulkan renderer,
# no deko3d and no shaders/ in the romfs.
# Run by tools/nx/build_nx.sh --game with the brls launcher, after the link.
# usage: bash tests/nx/test_launcher_video.sh <elf> <romfs dir> switch1|switch2
#   switch1  the ELF defines dkDeviceCreate and no SDL_Init; the romfs holds shaders/fill_vsh.dksh, fill_fsh.dksh and
#            fill_aa_fsh.dksh
#   switch2  the ELF defines SDL_Init and no dkDeviceCreate; the romfs holds no shaders/
# devkitA64's nm ($DEVKITPRO, default /opt/devkitpro). Exit 0 = PASS; 1 = a FAIL <what> line for each failed check;
# 64 = usage.
set -euo pipefail
[ $# -eq 3 ] || { echo "usage: $0 <elf> <romfs dir> switch1|switch2" >&2; exit 64; }
ELF="$1"; ROMFS="$2"; CONSOLE="$3"
case "$CONSOLE" in switch1|switch2) ;; *) echo "usage: $0 <elf> <romfs dir> switch1|switch2" >&2; exit 64 ;; esac
NM="${DEVKITPRO:-/opt/devkitpro}/devkitA64/bin/aarch64-none-elf-nm"
[ -f "$ELF" ] || { echo "FAIL no ELF at $ELF"; exit 1; }
[ -x "$NM" ] || { echo "FAIL no nm at $NM (devkitA64)"; exit 1; }

# the ELF's defined symbol names, one per line
names="$("$NM" --defined-only "$ELF" 2>/dev/null | awk 'NF >= 3 { print $3 }' | sort -u)"
[ -n "$names" ] || { echo "FAIL nm printed no defined symbol for $ELF"; exit 1; }
defines() { grep -qx "$1" <<<"$names"; }

fails=0
fail() { echo "FAIL $*"; fails=1; }
SHADERS=(fill_vsh.dksh fill_fsh.dksh fill_aa_fsh.dksh)
if [ "$CONSOLE" = switch1 ]; then
  defines dkDeviceCreate && echo "PASS  $(basename "$ELF") defines dkDeviceCreate (deko3d)" \
    || fail "$(basename "$ELF") does not define dkDeviceCreate: borealis is not on deko3d (or the stub launcher)"
  defines SDL_Init && fail "$(basename "$ELF") defines SDL_Init: SDL3 is linked on Switch 1" \
    || echo "PASS  $(basename "$ELF") defines no SDL_Init"
  if [ ! -d "$ROMFS" ]; then
    fail "no romfs at $ROMFS (the deko3d shaders go in romfs:/shaders/)"
  else
    for s in "${SHADERS[@]}"; do
      if [ -s "$ROMFS/shaders/$s" ]; then echo "PASS  romfs shaders/$s ($(wc -c <"$ROMFS/shaders/$s" | tr -d ' ') bytes)"
      else fail "romfs has no shaders/$s (dk_renderer.cpp loads romfs:/shaders/$s)"; fi
    done
  fi
else
  defines SDL_Init && echo "PASS  $(basename "$ELF") defines SDL_Init (SDL3)" \
    || fail "$(basename "$ELF") does not define SDL_Init: SDL3 is not linked on Switch 2"
  defines dkDeviceCreate && fail "$(basename "$ELF") defines dkDeviceCreate: deko3d is linked on Switch 2" \
    || echo "PASS  $(basename "$ELF") defines no dkDeviceCreate"
  if [ -e "$ROMFS/shaders" ]; then fail "romfs holds shaders/ on Switch 2 (only deko3d reads it)"
  else echo "PASS  romfs holds no shaders/"; fi
fi
if [ "$fails" = 0 ]; then echo "test_launcher_video ($CONSOLE): all passed"; exit 0; fi
echo "test_launcher_video ($CONSOLE): failed"; exit 1
