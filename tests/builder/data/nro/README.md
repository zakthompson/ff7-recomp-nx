# NRO test fixtures

Tiny synthetic programs for `tests/builder/test_nro.py`. No game code or data. Rebuild them with
`tools/nx/make_nro_golden.sh` (needs devkitPro: devkitA64, libounce's `switch.ld`, elf2nro, nacptool, build_romfs).

| File | What it is |
| --- | --- |
| `tiny.elf` | A freestanding AArch64 program (`.crt0` entry plus MOD0 header, a code, a rodata and a data segment, an 8 KB bss), linked with libounce's `switch.ld`, `-pie`, `--build-id=sha1`, 4 KB pages |
| `tiny-undef-exit.o` | A relocatable AArch64 object whose code calls `exit`, so `exit` is an undefined symbol in it |
| `tiny.icon.jpg` | 35 bytes standing in for an icon (elf2nro copies the bytes unseen) |
| `tiny.nacp` | `nacptool --create "Tiny NRO" "ff7-recomp-nx tests" 1.0` |
| `tiny.romfs` | `build_romfs` of a folder holding `a.txt` and `sub/b.txt` |
| `tiny.nro` | `elf2nro tiny.elf tiny.nro --icon=tiny.icon.jpg --nacp=tiny.nacp` |
| `tiny-romfs.nro` | The same plus `--romfs=tiny.romfs` |

Values the tests check the reader against (the script prints them):

- `.text` sha256 (`aarch64-none-elf-objcopy -O binary --only-section=.text tiny.elf text.bin`, then `shasum -a 256`):
  `28c73258cae5067b4137debb45c71921ccdddb123100f054fd8579b236b6a53a`
- Build id (`aarch64-none-elf-readelf -n tiny.elf`): `fbfc0042b2f48120b5a0ca935f6fe5e1581fa2fa`
