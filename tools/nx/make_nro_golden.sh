#!/bin/bash
# Developer-only: rebuild the NRO test fixtures in tests/builder/data/nro/ with devkitA64 and devkitPro's elf2nro,
# build_romfs and nacptool. The player's builder never runs this; tests/builder/test_nro.py compares the Python NRO
# writer (builder/ff7nx/nro.py) with the files this makes.
#
#   DEVKITPRO=/opt/devkitpro tools/nx/make_nro_golden.sh
#
# Fixtures are tiny synthetic programs (no libc, no game code). Each stays under 64 KB.
set -euo pipefail
DKP="${DEVKITPRO:-/opt/devkitpro}"
BIN="$DKP/devkitA64/bin"
TOOLS="$DKP/tools/bin"
OUT="$(cd "$(dirname "$0")/../.." && pwd)/tests/builder/data/nro"
mkdir -p "$OUT"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/tiny.c" <<'EOC'
/* A freestanding NRO: .crt0 holds the entry branch and the MOD0 offset, then three loadable segments (code, rodata,
   data) and a bss, as libounce's switch.ld lays them out. */
__asm__(
    ".section .crt0,\"ax\"\n"
    ".global _start\n"
    "_start:\n"
    "    b 1f\n"
    "    .word __nx_mod0 - _start\n"
    "1:  b tiny_main\n"
    ".section .text.mod0,\"ax\"\n"
    ".global __nx_mod0\n"
    "__nx_mod0:\n"
    "    .ascii \"MOD0\"\n"
    "    .word _DYNAMIC - __nx_mod0\n"
    "    .word 0, 0, 0, 0, 0\n");

const char tiny_message[] = "tiny nro fixture, a synthetic program";
int tiny_counter = 7;
char tiny_scratch[0x2000];

int tiny_main(void) {
    tiny_scratch[0] = tiny_message[0];
    tiny_counter += tiny_scratch[0];
    return tiny_counter;
}
EOC

cat > "$WORK/undef.c" <<'EOC'
/* A relocatable object whose code calls exit: exit is an undefined symbol in it. */
void exit(int);
void tiny_undef_caller(void) { exit(0); }
EOC

"$BIN/aarch64-none-elf-gcc" -O1 -ffreestanding -fPIE -c "$WORK/tiny.c" -o "$WORK/tiny.o"
"$BIN/aarch64-none-elf-gcc" -nostdlib -nostartfiles -pie -T "$DKP/libounce/switch.ld" \
    -Wl,--no-dynamic-linker -Wl,--gc-sections -Wl,-z,text -Wl,-z,now -Wl,--build-id=sha1 -Wl,-z,max-page-size=0x1000 -Wl,-z,common-page-size=0x1000 \
    "$WORK/tiny.o" -o "$OUT/tiny.elf"
"$BIN/aarch64-none-elf-gcc" -O1 -ffreestanding -fPIE -c "$WORK/undef.c" -o "$OUT/tiny-undef-exit.o"

mkdir -p "$WORK/romfs/sub"
printf 'first romfs file\n' > "$WORK/romfs/a.txt"
printf 'second romfs file, in a folder\n' > "$WORK/romfs/sub/b.txt"
"$TOOLS/build_romfs" "$WORK/romfs" "$OUT/tiny.romfs"

# A small JPEG-looking blob stands in for the icon: elf2nro copies the bytes without looking at them.
printf '\377\330\377\340tiny icon, not a real picture\377\331' > "$OUT/tiny.icon.jpg"
"$TOOLS/nacptool" --create "Tiny NRO" "ff7-recomp-nx tests" "1.0" "$OUT/tiny.nacp"

"$TOOLS/elf2nro" "$OUT/tiny.elf" "$OUT/tiny.nro" --icon="$OUT/tiny.icon.jpg" --nacp="$OUT/tiny.nacp"
"$TOOLS/elf2nro" "$OUT/tiny.elf" "$OUT/tiny-romfs.nro" --icon="$OUT/tiny.icon.jpg" --nacp="$OUT/tiny.nacp" \
    --romfs="$OUT/tiny.romfs"

# The values test_nro.py checks the reader against.
"$BIN/aarch64-none-elf-objcopy" -O binary --only-section=.text "$OUT/tiny.elf" "$WORK/text.bin"
echo "text sha256: $(shasum -a 256 "$WORK/text.bin" | cut -d' ' -f1)"
"$BIN/aarch64-none-elf-readelf" -n "$OUT/tiny.elf" | grep "Build ID"
ls -l "$OUT"
