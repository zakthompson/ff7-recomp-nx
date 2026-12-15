# ff7-recomp-nx public MVP release: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or
> superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** a public 0.1.0 release. It has three self-contained builder packages (Windows x64, macOS Apple silicon,
Linux x64). The player's PC compiles the game with bundled clang and links it with bundled ld.lld against a runtime
block in the engine kit, with no devkitPro. The repo is ready to go public, with player and developer docs and the
leftover minors triaged.

**Architecture:**
- **At kit time:** on the Mac, with devkitPro, the kit build pre-links everything except the game code into one
  relocatable object, `link/runtime.o`, with GNU ld `-r`. It writes the final link's arguments, the linker script and
  a module-name object beside it.
- **On the player's PC:** the builder compiles the lifted C with clang, links with ld.lld and writes the NRO in
  Python (byte-equal to `elf2nro`).
- **Packaging:** the builder is frozen with PyInstaller. GitHub Actions packs it with a minimal LLVM and the kit, per
  OS.

**Tech Stack:**
- Python 3 (builder, kit tools, NRO writer), pytest;
- LLVM 23.1.5 (clang, ld.lld), GNU ld from devkitA64 (kit-time `-r` only);
- PyInstaller, GitHub Actions;
- C/C++ for the launcher and engine minors (Mac test runner, `tools/nx_check.sh`).

**Spec:** `docs/superpowers/specs/2026-12-14-nx-release-mvp-design.md` (approved 2026-12-14). Evidence:
`docs/NX_CONSOLE_QUEUE.md` Q-REL-1.

## Global Constraints

- **No devkitPro on the player's side.** The player installs nothing: no devkitPro, no Python, no pip, no PATH edits
  (spec §2.1, §4).
- **Never ship devkitPro's toolchain** (compiler, linker or tools) or anything presented as theirs. Their *libraries*
  go in the runtime block with full licence texts (spec §10 Q2).
- **No game code or data**, or anything derived from it, in the kit, the packages, the repo or its history.
  `tools/nx/guest_undefs.txt` holds only runtime symbol names the game objects call (libc, math, the recomp runtime).
- **Console exit-path safety** (spec §5):
  - no code after the atexit handlers;
  - no new `--wrap` of exit or start-up symbols;
  - no IPC sessions held across `__appExit`;
  - function-local statics constant-initialised and trivially destructible.

  The relink changes how the NRO is put together, not what runs.
- **The final ld.lld link never passes `--wrap`.** The wraps are applied once, at the kit's `-r` step. lld redirects
  every reference to a wrapped name, so a second wrap would turn `__wrap_exit`'s call to the real `exit` into a call
  to itself.
- **Licences:**
  - the repo is GPL-3;
  - LLVM is Apache-2.0 WITH LLVM-exception;
  - libgcc and libstdc++ are GPL-3 with the GCC Runtime Library Exception 3.1;
  - newlib is BSD-style;
  - each portlib and each vendored library carries its own licence.

  Every package and the kit carry the licence texts and where the sources are.
- **Versions and names:**
  - the LLVM pin is 23.1.5, the version Q-REL-1 tested;
  - the first version is 0.1.0, tagged `nx-v0.1.0`;
  - packages are named `ff7-recomp-nx-<version>-<os>.zip`, with `<os>` one of `windows-x64`, `macos-arm64`,
    `linux-x64`;
  - the kit is named `kit-switch2-<version>.zip`.
- **Personal details:** no home paths, `/Volumes/...` paths, LAN addresses or private logs in tracked files or
  packages. Use the placeholders `<user>`, `<store>` and `<console-ip>`.
- **Push rules:** push `nx` after reviewed work. Never force-push or rewrite old messages. Tags, releases and the
  public flip need Zak's go.
- **No GitHub issue is opened without Zak's explicit approval of that issue** (Zak, 2026-12-14).
- **Resource caps:**
  - `taskpolicy -b`, `FF7NX_JOBS=3`, one heavy job at a time, no reviewers alongside builds;
  - `tools/nx_check.sh --full` only for engine changes (Task 10) and at the end;
  - never search `/` or `/Volumes` (find, bfs, grep -r, mdfind): every subagent dispatch carries this line.
- **Builder output folder:** real builds reuse `--out /Volumes/Overflow/ff7-recomp-nx/build/q-m4b-4-r5`, which keeps
  the lift cache. A new folder means a fresh lift and compile.
- **FFNx and borealis changes:** they go through `patches/ffnx/nx-NNNN` and `patches/borealis/nx-NNNN`. Run
  `tools/setup.sh` again after any patch change.
- **Commits:** none have attribution trailers.

## Review Focus

1. **Windows symlinks.** The lift makes `ff7_en.exe` with `os.symlink`, and Windows refuses that without Developer
   Mode, so the first Windows build would fail at the lift. Expect a copy, no symlink. Task 7:
   `test_lift_without_symlink_privilege`.
2. **A FAT32 or exFAT target.** `--sd` to an SD card makes `os.link` fail with an errno outside
   (EXDEV, EPERM, EMLINK, ENOTSUP). Windows gives EINVAL or EACCES. Expect a copy with the note, no traceback.
   Task 7: `test_stage_link_falls_back_on_any_oserror`.
3. **Paths with spaces, quotes or non-ASCII:**
   - the source is `C:\Users\José\Steam\steamapps\common\FINAL FANTASY VII`, or the package sits in `Program Files`;
   - lld on Windows reads response files with Windows quoting.

   Expect the build to work, and the Windows console not to raise `UnicodeEncodeError`. Task 5:
   `test_link_rsp_round_trips_spaces_and_unicode`. Task 7: `test_log_survives_cp1252_console`. Task 13:
   `test_prompt_strips_quotes_from_pasted_path`.
4. **macOS Gatekeeper.** A downloaded package's `clang` is quarantined, so the first run fails with "cannot be
   opened" or a kill (exit -9, or an `OSError` with EPERM). Expect one builder line that names the `xattr` command
   from the README. Task 5: `test_quarantined_clang_message`.
5. **A second run after an update.** A new package carries a new kit. Expect the lift to be reused when LIFTVERSION
   is unchanged, the guided prompt to offer the last answers, and the old kit's unpacked folder to be left alone.
   Task 13: `test_guided_offers_last_settings`. Task 5: `test_new_kit_reuses_lift_and_objects_by_key`.

---

## File Structure

| File | Responsibility |
|---|---|
| `builder/ff7nx/elf.py` (new) | Minimal ELF64 little-endian reader: sections, segments, symbols, build-id, `.text` hash |
| `builder/ff7nx/nro.py` (new) | NRO writer, byte-equal to `elf2nro --icon --nacp [--romfs=<image>]` |
| `tools/nx/guest_undefs.py` (new), `tools/nx/guest_undefs.txt` (new) | The game objects' external undefined symbols (44 today) |
| `tools/nx/make_runtime_block.py` (new) | Kit-time `-r` block, module-name object, derived linker script, final.args |
| `tools/nx/compare_links.py` (new) | The go/no-go comparison: GCC link against block + lld link of the same clang objects |
| `builder/ff7nx/kitformat.py`, `tools/nx/make_kit.py`, `tools/nx/kit_gate.py`, `tools/nx/build_kit.sh` | Kit format 2 |
| `builder/ff7nx/toolchain.py`, `kit.py`, `compile.py`, `link.py`, `lift.py`, `builder/ff7nx_build.py` | The LLVM-only builder |
| `tools/release/llvm.json` (new), `tools/nx/fetch_llvm.py` (new) | Pinned LLVM downloads (developers, CI, packaging) |
| `builder/ff7nx/frozen.py` (new), `builder/ff7nx-builder.spec` (new), `builder/ff7nx/version.py` (new) | Frozen app: app dir, run-script mode, self-test, version |
| `builder/ff7nx/steam.py` (new), `builder/ff7nx/guided.py` (new), `builder/ff7nx/sdcopy.py` (new) | Steam detection, the guided prompt, `--sd DIR` |
| `tools/release/make_package.py` (new), `tools/release/THIRD-PARTY-NOTICES.md` (new) | Per-OS zip assembly and notices |
| `.github/workflows/release.yml`, `.github/workflows/ci.yml` (new) | Packages per OS; builder tests on PRs (Linux and Windows) |
| `tools/release/public_scan.py` (new) | Tree and history scan before the flip |
| `README.md`, `CONTRIBUTING.md`, `docs/DEVELOPMENT.md`, `docs/RELEASING.md`, `.github/ISSUE_TEMPLATE/*` | Docs |
| `docs/release/minors-for-zak.md` (new) | The minors not fixed here, one by one, for Zak to decide (fix now, track how, or drop) |

## Minors triage (spec §6.6)

The source is `docs/superpowers/plans/2026-12-04-nx-m4b-launcher-rulings.md`, "Deferred minors". The rules:
- **Fix:** player-visible behaviour, crash or data-loss windows, wrong log lines a bug report relies on. Each fix
  names its task.
- **Issue (Zak decides):** real, but not fixed by this plan. Task 15 writes each into `docs/release/minors-for-zak.md`
  with a short description and Claude's suggestion. **No GitHub issue is opened without Zak's explicit approval**
  (Zak, 2026-12-14): he decides per item whether it is fixed before release, how it is tracked, or dropped.
- **Close:** obsolete, covered by later work, Java-equal by design, or comment-only. Task 15 notes them in the rulings
  doc as closed.

| Ledger item | Ruling |
|---|---|
| Task 4 (2): unreadable env.txt makes write_launcher_env drop the user's lines | **Fix, L1** (Task 8) |
| Task 8: journal removed when remove_tree(old) fails, so the name is refused forever | **Fix, L2** (Task 8) |
| Task 8: a concurrent same-name placement treats an in-flight journal as stale | **Fix, L3** (Task 8): one placement per name, test pins it |
| Task 14 (7): Settings clear-cache overlaps Play's CacheRefresh | **Fix, L4** (Task 8) |
| Task 15 (1): Downloads Retry skips busy().trimming; run_trim_now doesn't re-check pending | **Fix, L5** (Task 8) |
| Task 15 (10): mod_of(file)->title() null at mods_tab.cpp:309 | **Fix, L6** (Task 8) |
| Task 14 (3): a fail-safe Play refusal leaves curl aborted for the session | **Fix, L7** (Task 8) |
| Task 8 M10: stale dict log line | **Fix, L8** (Task 8) |
| Task 14 (2): Settings shows a stored aspect 3 and the legacy speed/turbo wrongly | **Fix, U1** (Task 9) |
| Task 15 (6): the enqueue toast overcounts | **Fix, U2** (Task 9) |
| Task 15: the mod page stays on "Checking your installed mods for conflicts…" | **Fix, U3** (Task 9) |
| Task 15 (9): profile_name byte truncation splits UTF-8 | **Fix, U4** (Task 9) |
| Task 16 (1) and the later Task 16 item: Play refused or waiting silently during the first menu-sound load | **Fix, U5** (Task 9): a "One moment…" row, Play goes ahead when loaded |
| Task 16 (7): in-game help says Select, which is − on Switch | **Fix, U6** (Task 9) |
| F3: end_mode clear_popup_msg() hides unrelated popups | **Fix, E1** (Task 10) |
| R5: the crash-report read-back keeps the 4 newest of any program | **Fix, E2** (Task 10): filter by our program id |
| Task 2: ftp.py's size+date skip can skip a same-size NRO | **Fix, B1** (Task 7) |
| Task 2 (6): tools/setup.ps1 stale | **Fix** (Task 15): delete it |
| UPSTREAM_SYNC.md labels (:127/:135/:137/:138/:153) | **Fix** (Task 15) |
| Task 14 (4): a ui::start throw skips the join and takes the svcExitProcess branch | **Issue** (start-up ordering near the exit path: needs its own console check) |
| Task 1 (1): nx_check --full green with SKIPPED movie steps | Issue |
| Task 2 (2) CONFIGURE_DEPENDS; (3) test_sdl_names not in --fast; (5) the romfs carries borealis demo assets | Issue (three) |
| Task 3 (2) mtime_ms whole-second; (4) test_settings .part assert | Issue (two) |
| Task 4 (5) test_profile_xml read-back; (6) scale cap reads the first line only | Issue (two) |
| Task 6: PreviewCache doesn't log a failed write_atomic | Issue |
| Task 7: installed/up_to_date read at add time; DNS lookup not cancellable; the test gaps (request sequence, pause during Installing) | Issue (three) |
| Task 8 M3, M4, M5, M6, M7: 7z/zip limits (not cancellable mid-decode, stored 7z over 256 MB, dictionary cap, free-space counts) | Issue (one, listed) |
| Task 2: global() recreates the pool after shutdownGlobal; the guard scans tracked files only | Issue (two) |
| Task 9 M6: test gaps | Issue |
| Task 10: SOUND_FOCUS_ERROR not debounced; mod_files on a pool thread | Issue (two) |
| Task 11: a crash after the swap, before mark, leaves a trim unlocked; g_rewriting race | Issue (two) |
| Task 12: a transiently rejected 120 Hz request isn't retried | Issue |
| Task 14 (9), Task 15 (4), Task 16 (5), F3 M3, R5: test gaps | Issue (one, listed) |
| Task 14 (11): Language on two pages; Task 15 (5): per-mod conflict notes; (7) choices() per tick; (8) record_installed on the main thread | Issue (four) |
| Task 15: the "Checking…" toast only shows while a reader runs | Issue |
| F3 M1: a higher combo released fires a held lower one; "Waiting for shortcut input" fades early | Issue (two) |
| Everything else in the list: Task 1 (2); Task 2 (4) SDL_Quit (exit path: never); Task 3 (1)(3)(5); Task 4 (1)(3)(4); Task 5 (3)(4)(5); Task 6 narrowing; Task 2 Stage::Inited, version line, Vulkan and fontLoader leaks, the dead null check, A/B and erpt items, PARKED; Task 7 remaining; Task 8 M11-M14, R25; Task 2 converge_before_exit (exit path: no change); Task 9 M7, confinement, double slash, utime; Task 10 bounds and stamp; Task 11 lower-casing and carries; Task 12 parser and frame rates (passed Q-M4b-4); Task 14 (1)(5)(6)(8), the unreachable refusal, smoke; Task 15 (2)(3)(11), Remove during warm-up; Task 16 (2)(3)(4)(6), play_writing; battle_menu dead code; catch_up row; the Q-M4b-4 long line; page_sides; F3 M2, M4, M5, held L3, the test model; R5 gaps, D-pad Done | Close |

---

## Phase 1: the link without devkitPro (spec §6.2 and §6.4.1, first: everything depends on it)

### Task 1: ELF reader and NRO writer

**Files:**
- Create: `builder/ff7nx/elf.py`, `builder/ff7nx/nro.py`
- Create: `tools/nx/make_nro_golden.sh`, which builds the test fixtures with devkitA64 (developer-only)
- Create: `tests/builder/data/nro/` (`tiny.elf`, `tiny.nro`, `tiny-romfs.nro`, `tiny.icon.jpg`, `tiny.nacp`,
  `tiny.romfs`, `README.md` saying how they were made)
- Test: `tests/builder/test_nro.py`

**Interfaces:**
- Produces:
  - `class ElfError(Exception)`;
  - `read_elf(path: str) -> Elf`, ELF64 AArch64 little-endian only;
  - `Elf.sections: list[Section]` (name, type, flags, addr, offset, size, align);
  - `Elf.segments: list[Segment]` (type, flags, offset, vaddr, filesz, memsz, align);
  - `Elf.section(name) -> Section | None`;
  - `Elf.data(section) -> bytes`;
  - `Elf.symbols() -> list[Symbol]` (name, value, size, bind, type, shndx; `shndx == 0` is undefined);
  - `Elf.build_id -> bytes | None`;
  - `text_sha256(elf_path: str) -> str`;
  - `write_nro(elf_path: str, out_path: str, icon: str, nacp: str, romfs: str | None) -> None`.

- [ ] **Step 1: Make the fixtures.** Write `tools/nx/make_nro_golden.sh`. It compiles a tiny freestanding program
  with devkitA64 and libounce's `switch.ld` (no libc, a few KB), then runs `elf2nro` twice: once with `--icon` and
  `--nacp`, once adding `--romfs=tiny.romfs` (made by `build_romfs` from a two-file folder). It writes into
  `tests/builder/data/nro/`. Keep every file under 64 KB. Note the commands in its README.md.
- [ ] **Step 2: Write the failing tests** in `tests/builder/test_nro.py`:
  - `test_nro_matches_elf2nro`: `write_nro(tiny.elf, out, tiny.icon.jpg, tiny.nacp, None)`, then
    `out` bytes `== tiny.nro` bytes.
  - `test_nro_with_romfs_matches_elf2nro`: the same with `romfs=tiny.romfs`, compared with `tiny-romfs.nro`.
  - `test_text_sha256_matches_objcopy`: `text_sha256(tiny.elf)` equals the hash recorded in the fixtures' README
    (`objcopy -O binary --only-section=.text`).
  - `test_build_id_read`: `read_elf(tiny.elf).build_id` equals the bytes `readelf -n` shows, recorded in the README.
  - `test_rejects_non_elf_and_truncated`: `ElfError` for random bytes, for a 32-bit ELF header, and for `tiny.elf`
    cut to 100 bytes.
  - `test_real_game_elf_matches_elf2nro`: skipped unless `FF7NX_REAL_ELF` and `DEVKITPRO` are set. It compares
    `write_nro` with `elf2nro` on that ELF, using the kit's icon, nacp and romfs image.
- [ ] **Step 3: Run them** with `$PY -m pytest -q tests/builder/test_nro.py`. Expect FAIL (module missing).
- [ ] **Step 4: Implement `elf.py` and `nro.py`.** Follow switch-tools' `elf2nro.c` (ISC; cite the commit read).
  The writer needs the NRO header, the MOD0 offset, the three segments padded to their alignment, the build id from
  the GNU note, the bss size, and the ASET asset header with the icon, NACP and romfs offsets. Stdlib only.
- [ ] **Step 5: Run them again.** Expect PASS, and the real-ELF test PASS on the Mac with
  `FF7NX_REAL_ELF=<a game ELF from build/q-m4b-4-r5>`.
- [ ] **Step 6: Commit** with "builder: an NRO writer and ELF reader in Python (byte-equal to elf2nro)".

### Task 2: The runtime block at kit time

**Files:**
- Create: `tools/nx/guest_undefs.py`, `tools/nx/guest_undefs.txt`, `tools/nx/make_runtime_block.py`
- Test: `tests/nx/test_runtime_block.py` (pure: the argv transforms, on a recorded fixture
  `tests/nx/data/collect2_line.txt`, with paths replaced by `<dkp>` and `<build>`)

**Interfaces:**
- Consumes: the game ELF link line from `ninja -t commands ff7-recomp-nx.elf` in `build/nx-kit`, read with
  `make_kit.py`'s `_command`.
- Produces, for Task 4 to import:
  - `driver_ld_argv(gxx_cmd: list[str], env: dict) -> list[str]`: the real `ld` argv, from the driver run with
    `-###` and the guest `@rsp` slot removed;
  - `relocatable_argv(ld_argv: list[str], undefs: list[str], out: str, map_out: str) -> list[str]`;
  - `final_args(ld_argv: list[str]) -> list[str]`: the template, using only the tokens `@KIT@`, `@OUT@` and
    `@GUEST_RSP@`;
  - `module_name_object(ref_section: bytes, out: str, as_tool: str) -> None`;
  - `derive_linker_script(src: str, dst: str) -> None`;
  - `make_block(build_dir: str, out_dir: str, undefs_path: str) -> BlockReport`.

  `make_block` writes `out_dir/{runtime.o, runtime.map, module_name.o, switch.ld, final.args, WRAPPED}`.
- CLI: `make_runtime_block.py <build_dir> <out_dir>`, and `guest_undefs.py <obj_dir> --nm <llvm-nm>`, which prints
  the sorted external undefined symbols.

- [ ] **Step 1: Generate the symbol list.** Run
  `guest_undefs.py /Volumes/Overflow/ff7-recomp-nx/spike/out-clang/obj --nm <llvm-nm>` and save the output as
  `guest_undefs.txt`. Expect 44 names: libc and math (`memset`, `memmove`, `sin`, …), `g_*` registers, `recomp_*`,
  `ff7_*`. Fail if any of `exit`, `_exit`, `abort`, `threadCreate`, `threadClose` or `pthread_create` is in it.
- [ ] **Step 2: Write the failing tests:**
  - `test_relocatable_keeps_wraps_and_requires`: the output has `-r`, `--unique`, every `--wrap=` and
    `--require-defined=` from the input, and `--allow-multiple-definition`.
  - `test_relocatable_drops_final_only`: none of `-pie`, `--gc-sections`, `-T`, `--build-id*`, `-z *`,
    `--nx-module-name`, `--no-dynamic-linker` or `--spare-dynamic-tags*`.
  - `test_relocatable_adds_one_u_per_undef`: `-u memset` and the rest, in the list's order, before the first input
    file.
  - `test_relocatable_keeps_input_order`: crt objects, `nx_*.o`, archives and `-l` libraries in the collect2 order.
  - `test_final_args_has_no_wrap`: no `--wrap` in `final_args`.
  - `test_final_args_shape`: it holds `-T @KIT@/link/switch.ld`, `-pie`, `--no-dynamic-linker`, `--gc-sections`,
    `-z text`, `-z now`, `-z nodynamic-undefined-weak`, `-z pack-relative-relocs`, `--build-id=sha1`, each
    `--require-defined=`, `--allow-multiple-definition`, `-Map=@OUT@.map`, `-o @OUT@.elf`,
    `@KIT@/link/module_name.o`, `@KIT@/link/runtime.o` and `@GUEST_RSP@`, in that input order.
  - `test_final_args_no_absolute_paths`: no argument holds `/` without a token.
  - `test_linker_script_lld_compatible`: `derive_linker_script` on libounce's `switch.ld` (fixture copy) writes the
    same file with only the changes it documents.
- [ ] **Step 3: Run them** with `$PY -m pytest -q tests/nx/test_runtime_block.py`. Expect FAIL.
- [ ] **Step 4: Implement it.**
  - The `-r` link runs devkitA64's `aarch64-none-elf-ld`, with `DEVKITPRO` set.
  - `module_name.o` is assembled with devkitA64's `as`. Its `.nx-module-name` section is byte-equal to that section
    in a reference ELF linked by today's GCC link. Read it with `elf.py` from `build/nx-kit`'s reference link, or
    from the spike's `out-clang/ff7-recomp-nx.elf`.
  - `WRAPPED` lists the six wrapped names, one per line.
  - `derive_linker_script` changes libounce's script only where lld rejects it. Each change gets a comment in the
    derived file.
  - `--spare-dynamic-tags=0` has no lld equivalent and is dropped. Task 3 checks the DT_ set.
- [ ] **Step 5: Run them again.** Expect PASS. Then run it for real:
  `taskpolicy -b $PY -I tools/nx/make_runtime_block.py build/nx-kit /Volumes/Overflow/ff7-recomp-nx/spike/block`.
  Expect `runtime.o` to be written, and `llvm-nm -u runtime.o` to list only symbols the game objects define (check
  against `llvm-nm --defined-only` of `out-clang/obj`), plus weak undefineds. Record the counts in the report.
- [ ] **Step 6: Commit** with "kit: the runtime block (ld -r of everything but the game), its final link arguments
  and module name".

### Task 3: The link comparison (go/no-go, spec §6.4.1)

**Files:**
- Create: `tools/nx/compare_links.py`
- Create: `docs/release/link-comparison.md`, the report with no machine paths
- Test: `tests/nx/test_compare_links.py`, the pure normalisers on small text fixtures

**Interfaces:**
- Consumes:
  - Task 1's `read_elf`;
  - Task 2's `out_dir`;
  - the spike's clang objects (`/Volumes/Overflow/ff7-recomp-nx/spike/out-clang/obj`);
  - kit `v2.0.10-306-ga09cea9`'s `link.args`, in `build/q-m4b-4-r5/.work/kit/`;
  - devkitA64 `g++` for the reference link;
  - LLVM 23.1.5's `ld.lld` and `llvm-objdump` (`/Volumes/Overflow/ff7-recomp-nx/spike/toolchains/llvm/...`).
- Produces: `compare(ref_elf, ref_map, new_elf, new_map, objs) -> Report`, and the CLI
  `compare_links.py --objs DIR --block DIR --old-kit DIR --ld PATH --objdump PATH --out DIR`. It exits 0 on PASS and
  1 on FAIL.

- [ ] **Step 1: Write the failing tests** for the normalisers:
  - `test_disasm_normalises_addresses`: two `llvm-objdump -d` excerpts that differ only in absolute addresses and
    PC-relative targets normalise equal;
  - `test_disasm_catches_changed_call_target`: `bl __wrap_exit` against `bl exit` normalise different.
- [ ] **Step 2: Implement the checks.** Link twice into `--out`:
  - the reference: `g++` with the old kit's `link.args`;
  - the new link: `ld.lld` with `final.args` and the block.

  Then check these. Each one is PASS or FAIL, with details in the report:
  1. Alloc sections by name: sizes equal. A difference in `.dynamic`, `.dynsym`, `.dynstr`, `.gnu.hash`,
     `.relr.dyn`, `.rela.dyn` or `.note.*` is listed and allowed only with a one-line reason in the report.
  2. Defined function and object symbols: the same set and sizes, locals included where both have them.
  3. Disassembly, normalised, identical for the functions defined by `nx_exit.o`, every `__wrap_*`, `exit`,
     `_exit`, `abort`, `__libnx_exit`, `__appExit`, `userAppExit` and `nx_main`'s `main`.
  4. Wrap resolutions: in both ELFs, every `bl`/`b` to `exit`, `_exit`, `abort`, `threadCreate`, `threadClose` or
     `pthread_create` comes from inside the matching `__wrap_*` body. The game objects' undefined symbols contain
     none of the six.
  5. No symbol is defined both by a game object and by `runtime.o`.
  6. `.nx-module-name` is byte-equal. The DT_ tag sets are equal apart from DT_NULL padding.
  7. TLS: `.tdata` and `.tbss` sizes and alignment, the PT_TLS segment, and every STT_TLS symbol's value are equal.
  8. `python3 -I tests/nx/test_exit_path_guard.py <new elf>` passes.
- [ ] **Step 3: Run the tests.** Expect PASS. Then run the comparison for real under `taskpolicy -b`.
- [ ] **Step 4: The gate.**
  - **PASS:** write the report, commit with "kit: the block + lld link matches the GCC link (go)", and go on.
  - **FAIL:**
    1. Fix in Task 2's code if the cause is in the block. Two rounds at most.
    2. If it still fails, rerun with Arm GNU `ld` from the Arm GNU Toolchain 15.2.rel1
       (`/Volumes/Overflow/ff7-recomp-nx/spike/toolchains/arm-gcc/...`) in place of lld, adding `--rsp-quoting`
       handling as needed. Record the result.
    3. If both fail, **stop. The release holds.** Report BLOCKED to the controller, which takes the report to Zak.

---

## Phase 2: the LLVM-only builder

### Task 4: Kit format 2

**Files:**
- Modify: `builder/ff7nx/kitformat.py`, `tools/nx/make_kit.py`, `tools/nx/kit_gate.py`, `tools/nx/build_kit.sh`
- Modify tests: `tests/nx/test_make_kit.py`, `tests/nx/test_kit_gate.py`, `tests/builder/conftest.py`
  (`make_fake_kit`)

**Interfaces:**
- Consumes: Task 2's `make_block` and Task 1's `read_elf`.
- Produces the kit layout, which `kitformat.py`'s docstring is updated to match:
  ```
  FORMAT            "2"
  VERSION NACP_VERSION LIFTVERSION COMPILEVERSION
  TOOLCHAIN         {"llvm": "23.1.5", "target": "aarch64-none-elf"}
  nacp.json         (kept: name, author, version)
  compile.args      clang flags; tokens @KIT@ @GEN@ only
  link/final.args   tokens @KIT@ @OUT@ @GUEST_RSP@ only
  link/runtime.o link/module_name.o link/switch.ld link/WRAPPED
  nro/ff7-recomp-nx.nacp   (nacptool, kit time)
  nro/romfs.bin            (build_romfs, kit time; absent in a stub-launcher kit)
  include/          as today + include/newlib/ (devkitA64's aarch64-none-elf/include, C headers only: no c++/)
  licenses/         the licence texts of everything in runtime.o and include/newlib (Task 14 lists them)
  lift/ sd/ MANIFEST.sha256
  ```
- Constants in `kitformat.py`: `FORMAT = "FORMAT"`, `KIT_FORMAT = "2"`, `LINK_DIR = "link"`,
  `FINAL_ARGS = "link/final.args"`, `RUNTIME_O = "link/runtime.o"`, `MODULE_NAME_O = "link/module_name.o"`,
  `LINKER_SCRIPT = "link/switch.ld"`, `WRAPPED = "link/WRAPPED"`, `NRO_NACP = "nro/ff7-recomp-nx.nacp"`,
  `NRO_ROMFS = "nro/romfs.bin"`, `LICENSES = "licenses"`. `TOKENS` becomes `(KIT, GEN, GUEST_RSP, OUT)`.
  `DEVKITPRO`, `RT`, `LINK_ARGS` and `ROMFS` are removed.
- `COMPILEVERSION` is the SHA-1 (16 hex) of `include/`, `compile.args` and TOOLCHAIN's `llvm`.

- [ ] **Step 1: Write the failing tests:**
  - `test_clang_compile_args`: from today's GCC guest compile line (the fixture), the output drops `-mtp=soft` and
    every `@DEVKITPRO@` include. It adds `--target=aarch64-none-elf`, `-nostdlibinc` and
    `-isystem @KIT@/include/newlib`, and keeps `-mcpu=cortex-a78c+crypto`, `-O1`, `-w`, `-fno-strict-aliasing`,
    `-ffp-contract=off`, `-ffunction-sections`, `-fdata-sections`, `-fPIC` and the forced include. The `-O2 … -O1`
    order is kept.
  - `test_kit_has_format_2_layout`: every path above is present, and no `rt/` or `link.args`.
  - `test_gate_refuses_devkitpro_token` and `test_gate_refuses_home_path_in_runtime_o`: a fake `runtime.o` holding
    `$HOME`'s bytes is refused.
  - `test_gate_refuses_cxx_headers_in_newlib`.
  - `test_compileversion_changes_with_llvm`.
- [ ] **Step 2: Run them.** Expect FAIL.
- [ ] **Step 3: Implement it.**
  - `make_kit.py` calls `make_block` and builds `nro/` with `nacptool` and `build_romfs`.
  - It copies the newlib headers and `licenses/` (the source texts are listed in Task 14; until then copy
    `COPYING.NEWLIB` and libounce's `licenses/` and leave a `TODO-Task14` file that the gate refuses in a release
    kit, that is, without `--allow-dirty`).
  - `kit_gate.py` scans every file, the binary block included, for the repo root, `$HOME`, `/Volumes/` and the
    `@DEVKITPRO@` token.
  - Verify the guest compile needs nothing from libounce or the portlibs: run clang with the new args and `-M` on
    three lifted sources (from the warm lift in `build/q-m4b-4-r5/.work/lift`). Every header must come from the
    kit's `include/` or clang's resource dir. Record the result in the commit message.
- [ ] **Step 4: Run them again.** Expect PASS. Then run `taskpolicy -b bash tools/nx/build_kit.sh`. Expect
  `build/kit/kit-switch2-<VERSION>.zip`, gate passed.
- [ ] **Step 5: Commit** with "kit: format 2 (runtime block, clang compile args, prebuilt NACP and romfs; no
  devkitPro paths)".

### Task 5: The builder compiles with clang and links with ld.lld

**Files:**
- Modify: `builder/ff7nx/toolchain.py` (rewritten), `kit.py`, `compile.py`, `link.py`, `builder/ff7nx_build.py`
- Create: `tools/release/llvm.json`, `tools/nx/fetch_llvm.py`
- Modify: `tests/builder/fakecc.py` (fake `clang` and `ld.lld`), `tests/builder/test_*.py`,
  `tools/nx/builder_e2e.sh`
- Test: `tests/builder/test_toolchain.py`, `test_link.py`, `test_kit.py`, `test_cli.py`

**Interfaces:**
- Consumes: Task 1 (`write_nro`, `text_sha256`, `read_elf`) and Task 4's kit layout.
- Produces:
  - `Toolchain(clang: str, ld: str, ld_flavour: str, llvm_version: str, llvm_dir: str)`, with `ld_flavour` either
    `"lld"` or `"gnu"`, from `ld --version`;
  - `find_toolchain(env: Mapping, llvm_dir: str | None) -> Toolchain`. The search order is `--llvm DIR`, then
    `$FF7NX_LLVM`, then `<frozen.app_dir()>/llvm`. Task 12 adds `frozen.app_dir`; until then it is the repo's
    `builder/..`. `ToolchainError` names what was looked for;
  - `compare(tc, kit_toolchain: dict) -> list[str]`, which returns warnings and never raises for a version mismatch;
  - `kit.compile_cmd(kit, tc, gen_dir, src, obj, debug) -> list` starts `[tc.clang, ...]`;
  - `kit.link_cmd(kit, tc, rsp, out_base) -> list` starts `[tc.ld, ...]`, with `--rsp-quoting=posix` when
    `ld_flavour == "lld"`;
  - `Kit` gains `final_args: list` and `wrapped: frozenset` and loses `link_args`. `open_kit` refuses a kit without
    `FORMAT` with: "this kit is for the devkitPro builder (kit format 1); use the builder that came with it, or a
    newer kit";
  - `link.link_nro(kit, tc, objs, out_dir) -> LinkReport`, unchanged in shape. It raises `LinkError` when a game
    object's undefined symbols include a name in `kit.wrapped`;
  - the object cache key `…-clang<version>-<g|nog>`;
  - `fetch_llvm.py --os {macos-arm64,windows-x64,linux-x64} --dest DIR` downloads and checks llvm.json's sha256,
    then unpacks the minimum: `bin/clang` (plus the `clang-23` it links to), `bin/ld.lld` (with `lld` on Windows,
    copied as `ld.lld.exe`), `lib/clang/23/include/`, and `LICENSE.TXT`.
- CLI:
  - `--llvm DIR` is new;
  - `--allow-toolchain-mismatch` is accepted, and logs once
    `toolchain: --allow-toolchain-mismatch is ignored: this builder has one toolchain (LLVM <ver>)`;
  - the toolchain step logs `toolchain: LLVM <ver> (clang, ld.lld) from <dir>`.

- [ ] **Step 1: Write the failing tests:**
  - `test_find_toolchain_order`: `--llvm` wins over `FF7NX_LLVM`, which wins over the app dir.
  - `test_missing_llvm_message`: the message names all three places.
  - `test_compile_cmd_is_clang`.
  - `test_link_uses_final_args_and_nro_writer`: fake `ld.lld` writes a copy of `tiny.elf`. `link_nro` writes an NRO
    equal to `write_nro`'s output, the `.text` hash comes from `text_sha256`, and no `nacptool`, `elf2nro` or
    `objcopy` is run.
  - `test_link_refuses_wrapped_guest_ref`: a fake object, built with `elf.py`-compatible bytes from a fixture, with
    an undefined `exit` raises `LinkError` naming `exit`.
  - `test_link_rsp_round_trips_spaces_and_unicode` (Review Focus 3): object paths
    `C:\Users\José\a b\recomp_0000.o` and `/tmp/a "q"/x.o`. Fake `ld.lld` parses the rsp with POSIX rules and gets
    them back exactly, and `--rsp-quoting=posix` is in the command.
  - `test_quarantined_clang_message` (Review Focus 4): fake clang exits -9, or raises `PermissionError`. The
    `CompileError` text names `xattr -dr com.apple.quarantine <package folder>` on macOS (monkeypatched
    `sys.platform`).
  - `test_old_kit_refused`: a format-1 fake kit is refused with the message above.
  - `test_allow_toolchain_mismatch_ignored`.
  - `test_new_kit_reuses_lift_and_objects_by_key` (Review Focus 5): two fake kits with the same LIFTVERSION and
    COMPILEVERSION. The second run logs `lift: cached` and reuses every object.
- [ ] **Step 2: Run them** with `$PY -m pytest -q tests/builder`. Expect the new tests to FAIL.
- [ ] **Step 3: Implement it.**
  - `ToolchainError` and `find_toolchain` move off devkitPro entirely. Remove `tool_env`'s `DEVKITPRO`; clang and lld
    need no environment.
  - Fill `tools/release/llvm.json` with the three LLVM 23.1.5 release assets: URL, sha256 and the top folder inside.
    Check them against the release's asset list on GitHub. The macOS asset is the one the spike used.
  - Update `builder_e2e.sh` to fetch LLVM into `$FF7_NX_STORE/llvm/23.1.5` and pass `--llvm`.
- [ ] **Step 4: Run them again.** Expect all of `tests/builder` to PASS.
- [ ] **Step 5: The real build on the Mac.** Run
  `taskpolicy -b $PY -I builder/ff7nx_build.py --kit build/kit/kit-switch2-<VERSION>.zip --ff7 "<the Steam FF7 folder>" --out /Volumes/Overflow/ff7-recomp-nx/build/q-m4b-4-r5 --llvm $FF7_NX_STORE/llvm/23.1.5`.
  Expect:
  - the lift is cached;
  - 836 objects are compiled, in about 13 minutes;
  - the link logs the NRO;
  - `compare_links.py` check 3 (the exit-path disassembly), run on this ELF against Task 3's new ELF, gives equal
    output.
- [ ] **Step 6: Commit** with "builder: LLVM only (clang compile, ld.lld link, NRO written in Python)".

### Task 6: Version 0.1.0 and the `nx-v` tags

**Files:**
- Modify: `src/nx/CMakeLists.txt:112-133`, `tools/nx/make_kit.py`
- Create: `builder/ff7nx/version.py`
- Test: `tests/nx/test_make_kit.py` (version parsing), `tests/builder/test_cli.py`

**Interfaces:**
- Produces:
  - `version.py` has `BUILDER_VERSION = "dev"`, which CI overwrites at package time with the tag's version;
  - `--version` prints `ff7nx-builder <BUILDER_VERSION>`;
  - the build log's first line names the builder and kit versions.
- Version rule (CMake): `git describe --tags --match "nx-v*" --dirty`, with `nx-v` stripped:
  - on the tag, `0.1.0`;
  - after it, `0.1.0-3-gabc1234`;
  - with no `nx-v` tag yet, `0.0.0-g<abbrev7>[-dirty]`, from `git describe --always --dirty --abbrev=7`.

  The NACP keeps today's rule: more than 15 characters gives the abbreviated hash. The kit's VERSION and the zip
  name follow.

- [ ] **Step 1: Write the failing tests:**
  - `test_version_from_describe`: a table of describe outputs to (VERSION, NACP_VERSION), including
    `nx-v0.1.0` → `0.1.0`/`0.1.0`, `nx-v0.1.0-3-gabc1234` → `0.1.0-3-gabc1234`/`gabc1234`, and the untagged and
    dirty cases. The rule lives in one function, `make_kit.version_names(describe: str) -> tuple[str, str]`. CMake
    calls `make_kit.py --version-names <describe>` at configure time to use it.
  - `test_cli_version`.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS. Then reconfigure `build/nx-kit`, and expect
  `ff7nx_version.txt` to say `version=0.0.0-g…`.
- [ ] **Step 3: Commit** with "nx: the fork's own version line (nx-v tags, 0.1.0)".

---

## Phase 3: the minors that are fixed (spec §6.6; the ruling table above)

### Task 7: Builder robustness for players (B1 and Review Focus 1-3)

**Files:**
- Modify: `builder/ff7nx/ftp.py`, `stage.py`, `lift.py`, `builder/ff7nx_build.py` (the Log class)
- Test: `tests/builder/test_ftp*.py`, `test_stage.py`, `test_cache.py`, `test_cli.py`

**Interfaces:**
- Produces:
  - `<out>/.pushed.json`, `{"<host>:<port>": {"<remote path>": "<sha256>"}}`. A file is skipped only when the remote
    size is equal **and** its sha256 matches what was last pushed to that host. Otherwise it is uploaded.
  - `Log` writes with `errors="replace"` on a stream that cannot encode the text.

- [ ] **Step 1: Write the failing tests:**
  - `test_push_uploads_same_size_changed_file` (B1): the remote has the same size and a newer date, the content
    differs, and it is uploaded.
  - `test_push_skips_unchanged_by_hash`.
  - `test_stage_link_falls_back_on_any_oserror` (Review Focus 2): `os.link` raises `OSError(errno.EINVAL)` and
    `OSError(errno.EACCES)`. Each time the file is copied and the note is logged once.
  - `test_lift_without_symlink_privilege` (Review Focus 1): `os.symlink` raises `OSError`. The lift runs with the
    exe copied to `<key>.tmp/ff7_en.exe`, and the copy is removed afterwards.
  - `test_log_survives_cp1252_console` (Review Focus 3): stdout is a `TextIOWrapper` over cp1252 with strict errors.
    Logging `José → …` doesn't raise.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS.
- [ ] **Step 3: Commit** with "builder: FTP push by content, copy fallbacks for symlinks and links, a console-safe
  log".

### Task 8: Launcher data and race fixes (L1-L8)

**Files:** the launcher sources the ledger lines name, under `src/launcher/`, and their tests in `tests/launcher/`.
The implementer opens each line's cited file first. Line numbers have moved since.

Each fix has a test that fails first, run with `tests/launcher/test_launcher.sh` (the Mac test runner):
- [ ] **L1** `test_write_env_keeps_unreadable_file`: env.txt exists but `load()` fails. `write_launcher_env` doesn't
  write, logs `launcher: env.txt could not be read: kept as it is`, and returns false.
- [ ] **L2** `test_journal_kept_when_old_tree_remove_fails`: `remove_tree(old)` fails, so the journal stays. The next
  `recover` finishes the removal, and the name is not refused after it.
- [ ] **L3** `test_one_placement_per_name`: a second placement of the same name while one is in flight waits (or is
  queued). The in-flight journal is never treated as stale. Route `install_local` through the worker, or guard it by
  name: the implementer picks one and states why.
- [ ] **L4** `test_clear_cache_waits_for_cache_refresh`: Settings' clear-cache job doesn't start while Play's
  CacheRefresh runs (`busy()`), and says so in its row.
- [ ] **L5** `test_retry_refused_while_trimming` and `test_run_trim_now_rechecks_pending`.
- [ ] **L6** `test_mods_tab_unknown_file_no_crash`: a file whose `mod_of()` is null shows its file name.
- [ ] **L7** `test_failsafe_refusal_restores_downloads`: after a refused Play, curl is resumed and the queue
  restored.
- [ ] **L8** `test_7z_dict_log_line_current`: the dictionary log line names the block being decoded.
- [ ] **Run** `tools/nx_check.sh --fast`. Expect it green.
- [ ] **Commit** with "launcher: data and race fixes before release (L1-L8)".

### Task 9: Launcher text and behaviour fixes (U1-U6)

**Files:** the launcher pages the ledger lines name (`src/launcher/ui/…`), with tests in `tests/launcher/`.

- [ ] **U1** `test_settings_shows_stored_aspect_and_legacy_speed`: a profile with aspect 3, and one with the legacy
  speed and turbo keys, show the values Play would use.
- [ ] **U2** `test_enqueue_toast_counts_added_only`: already-queued items are not counted.
- [ ] **U3** `test_mod_page_conflict_check_finishes_when_uncached`: a mod that stays uncached after the warm-up ends
  with "Conflicts could not be checked for this mod", not the "Checking…" row forever.
- [ ] **U4** `test_profile_name_truncates_on_utf8_boundary`.
- [ ] **U5** `test_play_waits_for_menu_sounds_with_row`: during the first bank load, Play shows "One moment…" and
  starts when the load ends. It is never refused for this.
- [ ] **U6**: the help text says "−" (Minus) where it said Select. The test pins the string.
- [ ] **Run** `tools/nx_check.sh --fast`. Expect it green.
- [ ] **Commit** with "launcher: text and Play-wait fixes before release (U1-U6)".

### Task 10: Engine fixes (E1, E2)

**Files:**
- E1: the shortcut code (`gamehacks.cpp` wiring through `patches/ffnx/nx-NNNN`, the next free number) and
  `tests/ffnx_port/test_shortcuts.cpp`
- E2: the crash-report read-back (`src/nx/…`, as the R5 ledger line cites) and its test

- [ ] **E1** `test_end_mode_keeps_other_popups`: a save-state popup shown during the shortcut window is still shown
  after `end_mode`. Only the shortcut's own message is cleared.
- [ ] **E2** `test_crash_reports_filtered_by_program_id`: of six reports, two from our program id among four
  others, the read-back keeps ours.
- [ ] **Run** `tools/setup.sh`, then `tools/nx_check.sh --full` (an engine change). Expect it green.
- [ ] **Commit** with "engine: shortcut popups and crash-report read-back fixes (E1, E2)".

### Task 11: The console card (spec §6.4.2): Q-REL-2, queued, not blocking

This is controller-run. No implementer is dispatched; the controller does it after Task 10.

- [ ] Run `taskpolicy -b bash tools/nx/build_kit.sh`, then the Task 5 Step 5 build command, into
  `/Volumes/Overflow/ff7-recomp-nx/build/q-m4b-4-r5`.
- [ ] Add "Q-REL-2: the release link on the console" to `docs/NX_CONSOLE_QUEUE.md` under Open:
  - the card's version;
  - Zak's steps, in one session:
    1. the launcher, then Play, then Quit to launcher;
    2. Quit to hbmenu;
    3. HOME → Close;
    4. a battle and a save;
    5. one mod install;
    6. 120 FPS 1x and 8x;
    7. the visible minors: U1 (Settings values), U2 (the toast), U5 (Play during the first sound load), U6 (the help
       text), E1 (a save-state message during a speed change);
  - what Claude reads in nx.log after it.

  Commit and push it.
- [ ] Tell Zak it's ready (FTP needed to push), and carry on with Task 12. When he reports back:
  - **pass:** mark it done in the queue;
  - **fail:** run systematic debugging before Task 17. The release waits.

---

## Phase 4: packages

### Task 12: The frozen builder

**Files:**
- Create: `builder/ff7nx/frozen.py`, `builder/ff7nx-builder.spec`
- Modify: `builder/ff7nx_build.py`, `builder/ff7nx/lift.py`
- Test: `tests/builder/test_frozen.py`

**Interfaces:**
- Produces:
  - `frozen.is_frozen() -> bool`;
  - `frozen.app_dir() -> str`: the folder holding the executable when frozen, else the repo root;
  - `frozen.lift_python_cmd() -> list[str]`: `[sys.executable]` from source, `[sys.executable, "--run-script"]`
    when frozen;
  - `default_kit(app_dir) -> str | None`: the one `kit/kit-switch2-*.zip`. A `KitError` names them when there are
    several;
  - `ff7nx-builder --run-script SCRIPT ARGS...` (hidden from `--help`): runs SCRIPT with `runpy.run_path` and
    `sys.argv = [SCRIPT, *ARGS]`, with `PCRECOMP`'s `tools/` on `sys.path` as `lift.py` sets it, and exits with its
    code;
  - `ff7nx-builder --self-test` checks, and prints PASS or FAIL for each:
    1. `import capstone, pefile`;
    2. the bundled clang compiles `kit/include` + a sample C file with the kit's compile.args;
    3. `ld.lld -r` of that object;
    4. `write_nro` on the bundled `tiny.elf` (it ships with the app as package data);
    5. the kit opens and its manifest checks.

    It exits 0 when all pass.
- `lift.ensure_lift`'s `python: str` becomes `python_cmd: list[str]`. Every `_run` call is `python_cmd + [script, ...]`.
  `missing_deps` is skipped when frozen, since the packages are bundled.

- [ ] **Step 1: Write the failing tests:**
  - `test_lift_python_cmd_source_and_frozen` (monkeypatched `sys.frozen`);
  - `test_run_script_sets_argv_and_exit_code`, on a temp script;
  - `test_default_kit_one`, `test_default_kit_none`, `test_default_kit_several_refused`;
  - `test_self_test_reports_each_check`, with fake tools.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS.
- [ ] **Step 3: A frozen build on the Mac.**
  - Run `pyinstaller builder/ff7nx-builder.spec` (onedir) into `/Volumes/Overflow/ff7-recomp-nx/build/pkg/`, with
    the PyInstaller and pin versions written into the spec's header comment.
  - Place `llvm/` (from `fetch_llvm.py`) and `kit/` beside it, then run `ff7nx-builder --self-test`. Expect all PASS.
  - Then run one full build with the frozen app into a **new** `--out /Volumes/Overflow/ff7-recomp-nx/build/frozen-e2e`.
    It lifts through `--run-script`, about 7 + 13 minutes, under `taskpolicy -b`. Expect the same `.text` sha256 as
    Task 5 Step 5's ELF.
- [ ] **Step 4: Commit** with "builder: a frozen app (PyInstaller): the lift in-process, --self-test, the package's
  kit by default".

### Task 13: The guided start and `--sd DIR`

**Files:**
- Create: `builder/ff7nx/steam.py`, `builder/ff7nx/guided.py`, `builder/ff7nx/sdcopy.py`
- Modify: `builder/ff7nx_build.py`
- Test: `tests/builder/test_steam.py`, `test_guided.py`, `test_sdcopy.py`

**Interfaces:**
- Produces:
  - `steam.FF7_APP_ID = "39140"`.
  - `steam.steam_roots(platform: str, env: Mapping, home: str, registry=None) -> list[str]`:
    - Windows reads `HKCU\Software\Valve\Steam\SteamPath` (injectable `registry`), then
      `%ProgramFiles(x86)%\Steam`;
    - macOS reads `~/Library/Application Support/Steam`;
    - Linux reads `~/.steam/steam`, `~/.local/share/Steam` and `~/.var/app/com.valvesoftware.Steam/.local/share/Steam`.
  - `steam.find_ff7(roots: list[str]) -> list[str]`: parses each root's `steamapps/libraryfolders.vdf` (a small
    KeyValues reader, `parse_vdf(text) -> dict`), and keeps the libraries listing app 39140 whose
    `steamapps/common/FINAL FANTASY VII` passes `check.check_install`.
  - `sdcopy.install_to(out: str, dest: str, reseed: bool, log) -> SyncReport`: copies `out/sd` over `dest`, and
    `out/sd-seed` only where the file is absent (or always, with `reseed`), with the same rules as `ftp.push`. It
    uses `SyncReport`'s counts and refuses a `dest` that is inside `out`.
  - `guided.data_dir(platform, env, home) -> str`: `%LOCALAPPDATA%\ff7-recomp-nx`,
    `~/Library/Application Support/ff7-recomp-nx`, or `$XDG_DATA_HOME|~/.local/share/ff7-recomp-nx`.
  - `guided.run_guided(ask: Callable[[str], str], say: Callable[[str], None], platform, env, home) -> list[str]`:
    returns the argv for `main`, and saves the answers to `<data_dir>/last.json`.
    - It asks for the FF7 folder (found ones numbered, or a pasted path), the target (1: a folder such as an SD card's
      root, which becomes `--sd`; 2: the console's FTP address, which becomes `--ftp`) and the languages (default
      `en`).
    - `--out` and `--work` go under `data_dir`.
    - It tells the player that the first build takes about 20 minutes and several GB under `data_dir`.
  - `main` with no arguments and an interactive stdin runs `run_guided`. On Windows it ends with "Press Enter to
    close" when frozen.
  - The new CLI option is `--sd DIR`, which can be given with `--ftp` or alone.

- [ ] **Step 1: Write the failing tests:**
  - `test_parse_vdf_libraryfolders`: a two-library fixture, both the old and the new vdf form.
  - `test_find_ff7_on_second_library`.
  - `test_steam_roots_windows_registry_then_default`, `test_steam_roots_linux_flatpak`.
  - `test_prompt_strips_quotes_from_pasted_path` (Review Focus 3): `"C:\Games\FINAL FANTASY VII" ` with the quotes
    and a trailing space is accepted.
  - `test_prompt_reasks_bad_ftp_address`: `192.168.1.5` with no port asks again with the example
    `<console-ip>:5000`.
  - `test_guided_offers_last_settings` (Review Focus 5): with `last.json` present, the first question is "Use the
    same settings as last time?". Yes gives the same argv.
  - `test_sd_copy_keeps_seed_files`, `test_sd_copy_refuses_dest_inside_out`.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS.
- [ ] **Step 3: Run it for real.** Run the frozen app (Task 12's) with no arguments on the Mac, answering with the
  Steam folder and `--sd` to a temp folder on Overflow. Expect the files there, laid out as an SD card's root.
- [ ] **Step 4: Commit** with "builder: a guided start (Steam found, SD folder or FTP, languages) and --sd".

### Task 14: Packages, notices and CI

**Files:**
- Create: `tools/release/make_package.py`, `tools/release/THIRD-PARTY-NOTICES.md`, `.github/workflows/release.yml`,
  `.github/workflows/ci.yml`
- Modify: `tools/nx/make_kit.py` (`licenses/`: the real list replaces the `TODO-Task14` file)
- Test: `tests/release/test_make_package.py`

**Interfaces:**
- Produces:
  - `make_package.py --os <os> --dist DIR --llvm DIR --kit ZIP --version V --out DIR`. It writes
    `ff7-recomp-nx-<V>-<os>.zip` with the top folder `ff7-recomp-nx-<V>-<os>/`: `ff7nx-builder[.exe]`, `_internal/`,
    `llvm/`, `kit/kit-switch2-<V>.zip`, `README.md`, `LICENSE` and `THIRD-PARTY-NOTICES.md`. It refuses when any of
    those is missing, or when any file under the folder holds `/Volumes/` or the builder machine's `$HOME`.
  - `THIRD-PARTY-NOTICES.md` names each component, its licence, the version and the source URL:
    - LLVM (clang, lld);
    - Python and PyInstaller's bootloader;
    - capstone, pefile;
    - devkitPro's newlib (with libsysbase), libstdc++ and libgcc (GPL-3 + GCC RLE 3.1);
    - libounce;
    - curl, zlib, minizip, libvulkan (the portlib);
    - FFmpeg (LGPL-2.1+, with how to relink: the kit ships the objects);
    - SDL3, borealis, yoga, fmt, tinyxml2, bgfx/bx/bimg/astcenc;
    - FFNx and its vendored libraries;
    - the Moonlight-Switch keyboard (GPL-3);
    - rcheevos.

    The kit's `licenses/` holds the full texts, and the package's notices file points at it.
- `release.yml`:
  - `workflow_dispatch` with the input `tag` (for example `nx-v0.1.0-rc1`);
  - a matrix of `windows-latest`/`windows-x64`, `macos-14`/`macos-arm64` and `ubuntu-22.04`/`linux-x64`;
  - steps: checkout at the tag; Python 3.12; `pip install` the pinned PyInstaller, capstone and pefile; write
    `version.py`; `fetch_llvm.py`; `gh release download <tag> --pattern 'kit-switch2-*.zip'`; PyInstaller;
    `make_package.py`; run `--self-test` from the unzipped package; `gh release upload`;
  - a last job computes `SHA256SUMS.txt` over the four assets (three zips and the kit) and uploads it;
  - it never publishes the release (it stays a draft).
- `ci.yml`: on `pull_request` and pushes to `nx`, `pytest -q tests/builder tests/release` on `ubuntu-22.04` and
  `windows-latest`.

- [ ] **Step 1: Write the failing tests:**
  - `test_package_layout` (fake dist, llvm and kit);
  - `test_package_refuses_missing_part`;
  - `test_package_refuses_home_path`;
  - `test_notices_list_every_kit_license`: every file in a fake kit's `licenses/` is named in the notices.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS.
- [ ] **Step 3: Check the workflows.** Run `actionlint` if available. Otherwise review them against GitHub's schema
  by reading. They can't run until the kit is on a draft release, and that happens in Task 17.
- [ ] **Step 4: Commit** with "release: per-OS packages, third-party notices, the release and CI workflows".

---

## Phase 5: docs and the public flip

### Task 15: Player and developer docs

**Files:**
- Rewrite: `README.md`
- Create: `CONTRIBUTING.md`, `docs/DEVELOPMENT.md`, `docs/RELEASING.md`, `docs/release/minors-for-zak.md`
- Modify: `.github/ISSUE_TEMPLATE/bug_report.md`, `docs/UPSTREAM_SYNC.md` (the label fixes),
  `docs/superpowers/plans/2026-12-04-nx-m4b-launcher-rulings.md` (each closed minor marked closed, 2026-12-14)
- Delete: `tools/setup.ps1`

Contents (the layout is the implementer's):
- **`README.md`** is the repo front page, and the package's README:
  - what this is (a recompilation, not an emulator);
  - what you need: the Steam FF7, a Switch 2 with homebrew (hbmenu), a PC (Windows x64, Apple-silicon Mac, Linux x64,
    labelled untested);
  - download from Releases; run `ff7nx-builder`; the guided start; the time and disk the first build needs;
    `--sd` or FTP; updating;
  - the macOS Gatekeeper step (`xattr -dr com.apple.quarantine <folder>`);
  - the controls and the launcher's main features;
  - the known issues: spec §7, each confirmed against `docs/NX_NOTES.md`, plus any open item found there;
  - the not-affiliated notice and the no-game-data statement;
  - credits (upstream ff7-recomp-android, FFNx, pcrecomp, borealis, Moonlight-Switch's keyboard);
  - a link to `docs/DEVELOPMENT.md`.

  No upstream Android text stays.
- **`docs/DEVELOPMENT.md`:**
  - devkitPro set-up (`dkp-pacman -S devkitA64 libounce ouncevk switch-zlib switch-curl switch-tools`);
  - `tools/setup.sh` and the patches;
  - `FF7_NX_STORE`;
  - the Mac test runner;
  - `tools/nx_check.sh --fast|--full`;
  - `tools/nx/build_kit.sh`;
  - running the builder from source with `--llvm`;
  - building a package locally;
  - testing on a console (FTP, nx.log);
  - the exit-path rule and why it exists.
- **`CONTRIBUTING.md`:**
  - what a PR needs: `nx_check --fast` green, tests for behaviour changes, no game bytes, no personal paths, the
    exit-path rule, patches through `patches/*`, a console check for engine or launcher changes, described in the
    PR;
  - the licence (GPL-3);
  - no upstream FFNx issues from this fork.
- **`docs/RELEASING.md`:** Task 17's steps as a repeatable list.
- **`docs/release/minors-for-zak.md`:** one entry per **Issue** row of the triage table: what it is, what a player
  or contributor would notice, Claude's suggestion (fix before release / track / drop) and the effort. Not filed
  anywhere: Zak decides each (see Task 17).

- [ ] **Step 1: Write them.** Run `tools/nx_check.sh --fast`, since its lints cover docs line length.
- [ ] **Step 2: Commit** with "docs: player README, development guide, contributing, releasing; minors for Zak;
  stale setup.ps1 removed".

### Task 16: The public-readiness scan

**Files:**
- Create: `tools/release/public_scan.py`, `docs/release/public-scan.md` (the report, with placeholders and counts only)
- Modify: the tracked files it flags
- Create: `tools/env.local.sh.example`, with `tools/env.local.sh` gitignored and sourced by `tools/env.sh` when present
- Test: `tests/release/test_public_scan.py`

**Interfaces:**
- Produces `public_scan.py tree|history [--json]`:
  - `tree`: tracked files holding a home path (`/Users/<name>/`, `/home/<name>/`, `C:\Users\<name>\`), `/Volumes/`,
    a private IPv4 (`192.168.x.x`, `10.x.x.x`, `172.16-31.x.x`), or a secret pattern (`ghp_`, `github_pat_`,
    `AKIA`, `-----BEGIN .*PRIVATE KEY-----`, `xox[abp]-`, `sk-ant-`);
  - `history`: every blob in `git rev-list --objects --all` that is over 5 MB, or whose name or magic matches game
    data (`.lgp`, `.exe` or `.dll` with an MZ header, `.fgt`, `.flevel`, FF7 file names from `check.REQUIRED`), plus
    the secret patterns over every blob's text;
  - exit 1 on any secret or game-data hit. Path and IP hits in history are reported, and allowed (spec §10 Q1).

- [ ] **Step 1: Write the failing tests:** `test_tree_flags_home_and_lan` and `test_history_flags_mz_blob`, on a
  temp git repo. `test_report_never_prints_the_value`: the report shows the file, the line and the kind, with the
  value masked.
- [ ] **Step 2: Run them, implement it, run them again.** Expect PASS.
- [ ] **Step 3: Scrub the tree.**
  - Docs: `<user>`, `<store>` and `<console-ip>`.
  - Tools: `FF7_NX_STORE` loses its `/Volumes/Overflow` default. It comes from `tools/env.local.sh` or the
    environment, and a script that needs it says so.
  - The console address is `FF7NX_CONSOLE`.
  - Zak's own `tools/env.local.sh` is written for him and stays untracked.

  Run `public_scan.py tree` and expect 0 hits. Run `public_scan.py history` and write its report.
- [ ] **Step 4: Commit and push** with "release: public-readiness scan; machine paths and the LAN address out of the
  tree". **Checkpoint:** the controller sends Zak the history report. The flip waits for his go.

### Task 17: The release candidate, Zak's runs, the release

This is controller-run, with Zak, and every outward step waits for his go.

- [ ] **Zak's minors decisions.** The controller brings `docs/release/minors-for-zak.md` to Zak as soon as Task 15
  has written it. For each item he decides: fix before release (the controller adds a fix task, run like Tasks 8-10,
  before the rc), track (as he says), or drop. Nothing is filed on GitHub unless he explicitly approves that item.
- [ ] All tasks done, then the whole-branch review (most capable model), its fix wave, and `tools/nx_check.sh --full`.
- [ ] With Zak's go:
  1. Tag `nx-v0.1.0-rc1` and push the tag.
  2. Build the kit at the tag (`build_kit.sh`, so VERSION is `0.1.0-rc1`).
  3. Create a **draft** release `nx-v0.1.0-rc1` with the kit attached.
  4. Run `release.yml` for it.

  Expect three packages and `SHA256SUMS.txt` on the draft, and every self-test PASS.
- [ ] Spec §6.4.3 and the Q-REL-2 pass (Task 11) together. Zak runs the Windows package on his PC with his FF7: the
  guided start, then the FTP push, then a short play on the console. The Linux CI self-test stands for Linux, which
  the README labels untested.
  - Problems are fixed, with an `-rc2` if needed.
- [ ] With Zak's go:
  1. Tag `nx-v0.1.0` and build the kit.
  2. Make the draft release with notes: what it is, the known issues, the checksums, "build your own from your copy
     of FF7".
  3. Run `release.yml`.

  Zak publishes the release and makes the repo public himself.
- [ ] After the flip: update the queue, NX_NOTES, the vault entity and the working memory.
