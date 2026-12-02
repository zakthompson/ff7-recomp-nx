# Switch notes

What the console has shown us, newest first. Each entry names where it came from: a log, a run,
a header. `docs/NOTES.md` keeps the Windows/Android history.

## Console setup

- **FTP** (2026-12-02, `tools/nx/ftp.py` against the console): the Switch 2 runs an ftpd at
  `192.168.1.27:1337` that takes an anonymous login. FEAT lists MDTM, MLST
  (`Type*;Size*;Modify*;Perm*;UNIX.mode;`), PASV, SIZE, TVFS and UTF8, but not MFMT. It reports
  mtimes in UTC but can't set them, so `ftp.py sync` counts a file as unchanged when its size
  matches and the remote copy is no older than the local one. A missing file gives
  `450 failed to open file` on RETR. The console's clock was about 7 s ahead of the Mac's.
- **Test loop**: Claude builds the program, uploads it with `tools/nx/ftp.py`, and says what to
  test. Zak launches it from the homebrew menu (in title takeover) and says when FTP is back
  up. Claude then reads the logs from `/ff7-recomp-nx/logs/`.

## Testing

One entry point, `bash tools/nx_check.sh [--fast | --full]`. It runs every step of its tier
(it doesn't stop at the first failure), writes each step's output to
`logs/nx_check-<time>/<step>.log`, prints a pass/fail table and exits nonzero if any step
failed.

- **fast** (the default; a few minutes): the guest-cast lint
  (`tools/lint_guest_casts.py` over `external/pcrecomp/runtime/{win32hle,recomp32}` and
  `src/{hle,host,mods,interp,ffnx_bridge}`; it must report 0 findings, so the tree is held to
  it, not only the tool), pytest on `tests/lint` and `tests/nx`, `tools/test_guest_mem.sh`,
  `tools/run_pcrecomp_selftests.sh`, `tools/test_mods.sh` and `tests/nx/test_setup_guard.sh`
  (`tools/setup.sh`'s unexported-work guard, on scratch repos).
- **full** (every engine change and every upstream pick; long): fast, then
  `tools/build_headless_mac.sh`, `tools/run_headless_mac.sh --all-bases` (window bases
  0x10000000000, 0x18000000000 and 0x10080000000, plus the save-state cycle),
  `tools/interp_difftest.sh 6000 4` and `tools/build_headless_android_flat.sh` (the flat,
  Android arm64 NDK build of the headless runner: a link check, it doesn't run on the Mac).

Prerequisites, checked before anything runs (a missing one is listed and the check exits 2):
the repo venv's python (`$FF7_NX_STORE/venv/bin/python3`, which `tools/env.sh` sets as
`$PY`; a system-python fallback doesn't count) with pytest, and Docker running (the flat-memory
runs use the `gcc:14` image). For full also `game/ff7_en.exe`, cmake and ninja, and an Android
NDK under `~/Library/Android/sdk/ndk/` (the newest is used; `FF7_FLAT_NDK` overrides).

The scripts are bash: run them as `bash tools/<name>.sh`, not from zsh. `tools/env.sh` can be
sourced from zsh as well (to get `$PY` and `$HOST_CC` in an interactive shell).
`tools/test_guest_mem.sh --no-docker` skips its Docker runs explicitly (logged); without the
flag, a missing Docker is a failure.

## Memory spike (Task 9)

`tools/nx/memspike` → `/switch/ff7-recomp-nx/ff7nx-memspike.nro`. Its log is
`/ff7-recomp-nx/logs/memspike.txt`.

### Findings

#### 2026-12-02: first run on the Switch 2

Source: `build/memspike.txt` (464 lines, fetched with `ftp.py get`), from the 4487464 build. It
ran in title takeover with a full-memory title (ProgramId 0x0400486024dec000), and completed
cleanly: every probe released its memory and the loader's heap was made whole again.

**Decision R20: the backing for `guest_mem_horizon.c` is probe A2** (svcMapPhysicalMemory into
the alias region).

- **Reserve:** `virtmemAddReservation` of 4 GB (the 2 GB window plus the R17 guard) inside the
  usable alias region. Find the range with an `svcQueryMemory` walk, not `virtmemFindAslr`:
  libounce's virtmem keeps every Find* result out of the alias region, as libnx does, and A1
  shows the kernel refuses physical memory anywhere else.
- **Commit:** `guest_mem_os_commit` is `svcMapPhysicalMemory`, in 2 MB (or 32 MB) granules.
  Commits are idempotent (R16), so only uncommitted runs reach the kernel.
- **Release:** `svcUnmapPhysicalMemory`.
- **Base:** a 4 GB-aligned address + 2 GB, so the base's low 32 bits are 0x80000000 and a host
  pointer truncated to 32 bits lands in the guard (R12/R17). The alias region has plenty of
  room: C2 found a 4 GB-aligned 2 GB window at 0x2a00000000.
- **Startup check:** M2 checks SystemResourceSizeTotal at startup. If it is 0, it stops with a
  clear message: "launch the homebrew menu by holding R on a different game".

**Why not probe B.** B works: the heap grows in 32 MB steps, and each piece is
`svcMapMemory`'d into the stack region. But `svcMapMemory` only maps into the stack region,
which is exactly 2 GB and already holds the main thread's 1 MB stack (at 0x4af44da000). It
can't hold a 2 GB window, let alone the 4 GB window plus guard. B also unmaps 14 times slower
than A.

**Memory budget (title takeover, this title).** TotalMemorySize is 9120 MB, of which
TotalNonSystemMemorySize is 9072 MB.

- **At start:** the loader takes nearly all of it for the heap it hands over. That heap is
  9001 MB at 0x12c2273000, and UsedMemorySize was 9116 MB, which left 4 MB.
- **After the shrink:** the spike's `__libnx_initheap` shrank the kernel heap from 9066 MB to
  194 MB. That 194 MB is the loader's ~66 MB below the handed heap, plus the program's own
  ~128 MB (mimalloc: 129 MB). This gave 8872 MB back to the kernel, and UsedMemorySize fell
  to 244 MB.
- **What the program can take:** about **8.7 GB (8875 MB)**, as Total − Used. The largest heap
  the kernel accepts is 9068 MB, which is 8874 MB above the 194 MB.
- **What `guest_mem_horizon.c` needs:** the same shrink at start, and the heap made whole again
  before returning to the loader.

| Item | Value |
|---|---|
| Address space | 39-bit: AddressSpaceSize 512 GB; ASLR region 0x8000000, 524160 MB |
| Alias region | 0x296c200000, 128 GB; AliasRegionExtraSize 0, so all of it is usable |
| Heap region | 0x12be200000, 12 GB |
| Stack region | 0x4ac6000000, exactly 2 GB; the main stack (1 MB, type 0xb) at 0x4af44da000 |
| Shadow-stack region | 0 / 0 (types 37/38 return 0) |
| SystemResourceSizeTotal | 48 MB (0.4 MB used); depends on the title |
| Tick frequency | 31.25 MHz |
| A1: `virtmemFindAslr` window + svcMapPhysicalMemory | refused at once: 2001-0110 (InvalidMemoryRegion) |
| A2: alias window, 32 × 32 MB | 1 GB, 0 bad pages. Map 1981 µs per 32 MB (~62 µs/MB, likely the kernel clearing pages); touch (one u64 per page) 197 µs; unmap 29 µs. UsedMemorySize 244 → 1268 MB (+1024) |
| B: heap grow + svcMapMemory into the stack region | 1 GB, 0 bad pages. Per 32 MB: grow 1999 µs + map 45 µs; touch 325 µs; unmap 413 µs; heap restore 727 µs |
| B: one large heap grow | ~62 µs/MB (from 194 MB to 9068 MB, 8874 MB, in 552 ms). Shrinking back costs ~6 ms. Sizes over the limit fail at once with 2001-0132 (LimitReached) |
| C1: 4 GB-aligned 2 GB in the ASLR region | reserves (0x1200000000), but nothing can back that region |
| C2: 4 GB-aligned 2 GB in the alias region | 0x2a00000000, and it backs like A2 (32 MB: map 1977 µs, unmap 33 µs) |
| C3 | the heap region could hold a 4 GB-aligned 2 GB range; the stack region can't |
| `envHasNextLoad` | yes: "Quit to launcher" can relaunch the program (§6.4) |
| `appletGetAppletType` | 0 (Application); `envHasHeapOverride` yes |

**SystemResourceSize caveat.** Mesosphere's svcMapPhysicalMemory refuses a process with no
system resource (`ResultInvalidState`). nx2-flow has seen Switch 2 titles with 0 MB. This
title has 48 MB, so A2 worked here. On a title with 0 MB it is expected to fail, but that is
untested on the Switch 2.

**Still unknown, for M2:**

- Whether A2 works when the taken-over title's SystemResourceSize is 0 (expected: no).
- How svcMapPhysicalMemory performs with granules smaller than 32 MB (2 MB): only 32 MB
  pieces were measured.
- Whether the ~2 ms per 32 MB commit matters at boot. The arena's first commit is 32 MB,
  about 2 ms.
- The Switch 1 numbers, from a separate run later.
