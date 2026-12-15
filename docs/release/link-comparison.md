# The link comparison: today's GCC link against the block + ld.lld link

Date: 2026-12-14. Result: **PASS** with ld.lld 23.1.5 (go). Spec: `docs/superpowers/specs/2026-12-14-nx-release-mvp-design.md`
section 6.4.1. Tool: `tools/nx/compare_links.py` (tests: `tests/nx/test_compare_links.py`).

## What was compared

The same 836 clang-compiled game objects (Q-REL-1's clang build), linked twice:

- **ref**: today's link, devkitA64 `g++` with kit `v2.0.10-306-ga09cea9`'s `link.args`. The fresh link is byte-identical
  to the ELF of the clang NRO Zak console-tested in Q-REL-1.
- **new**: the release's link, `ld.lld` with the runtime block (`tools/nx/make_runtime_block.py`: `runtime.o`,
  `module_name.o`, the derived `switch.ld`, `final.args`). Linked twice, byte-identical both times.

```
taskpolicy -b python3 -I tools/nx/compare_links.py --objs <store>/spike/out-clang/obj --block <store>/spike/block \
    --old-kit <store>/build/q-m4b-4-r5/.work/kit/v2.0.10-306-ga09cea9 \
    --ld <llvm>/bin/ld.lld --objdump <llvm>/bin/llvm-objdump --out <store>/spike/compare/final
```

(`<store>` is the build store, `<llvm>` the LLVM 23.1.5 release, `<dkp>` devkitPro.) It takes about 3.75 minutes: the
two links (25 s and 12 s) and two full disassemblies of `.text` (check 4).

## How a difference is judged

Addresses differ everywhere: the game objects now come after the runtime instead of before the archives, and each
linker lays out and pads on its own. So no check compares an address. Code is compared after normalisation: a
PC-relative target or an `adrp` pair becomes the symbol and offset it reaches, a branch through a range-extension
veneer becomes a branch to its target. Data pointers are compared by what they point to. Four code equivalences are
used, and each use is listed per function under check 3:

- **via veneer**: GNU ld reaches a function more than 128 MB away through a `*_veneer` (`adrp x16; add; br x16`), ld.lld
  through a `__AArch64ADRPThunk_*` or directly.
- **GOT load**: GNU ld loads `&sym` from a GOT slot (`adrp; ldr`), ld.lld relaxes the same relocation pair to
  `adrp; add`. The register gets the same address.
- **nop+adr**: ld.lld relaxes `adrp xN; add xN, xN, :lo12:sym` to `nop; adr xN, sym` when `sym` is in reach.
- **add #0 as nop**: `add xN, xN, #0, lsl #12` (a TPREL_HI12 of 0) changes nothing; ld.lld writes a `nop`.

A section size difference is allowed only when the tool accounts for it byte for byte: the dynamic sections (one-line
reasons), or the same map entries (name and size) in both links with the rest being veneers or thunks
(`.text.stub`/`.text.thunk`, in code only; any other linker output, script data included, must match), merged
constant pools whose constants are all in the reference's, dead LSDAs no FDE points into, the GOT's slot targets, or
`.eh_frame`'s records (check 9). Padding is not "whatever is left": the tool walks each differing section's map
entries in address order and fails on any gap (from the section's start, between entries, or to its end) that is not
smaller than the alignment of the entry after it (ld.lld's Align column; for GNU ld's map, which has none, the largest
power of two the entry's address allows) or, for the tail, the section's alignment. Anything else fails.

## Results

| # | Check | Result |
|---|---|---|
| 1 | Alloc section sizes | PASS: 10 sections differ in size and 2 empty ones exist in new only, each accounted for (below); every padding gap bounded by the next entry's alignment |
| 2 | Defined function and object symbols, relocated pointers | PASS: the same 122,605 apart from 500 GNU veneers, 8 lld thunks and 57 pool-local symbols; the 112,954 RELR pointers the same |
| 3 | The exit path's code | PASS: 42 of 42 functions identical after normalisation |
| 4 | Wrap resolutions | PASS: each of the six reached only from its `__wrap_`, in both; the same b/bl sites to the twelve |
| 5 | Strong definitions in both a game object and runtime.o | PASS: none; 10 weak/weak pairs, as today |
| 6 | `.nx-module-name`, DT_ tags | PASS: the name byte-equal; `__nx_dynamic` reads exactly RELA/RELASZ/RELR/RELRSZ, which match `.rela.dyn`/`.relr.dyn` in both; no RELA relocations, no PLT or JUMP_SLOT; equal (empty) pre-init arrays (R14) |
| 7 | TLS | PASS: the same block, `__tls_align`, STT_TLS values and 2,997 encoded TP offsets |
| 8 | `tests/nx/test_exit_path_guard.py <new elf>` | PASS |
| 9 | `.eh_frame` | PASS: one terminator at the end, registered from its start, the same 5 CIEs and 77,698 FDEs |
| 10 | Linker-script boundary symbols, MOD0 header | PASS: the 22 runtime boundary symbols and the 83 other NOTYPE symbols both links define mark the same places; the 14 MOD0 pointer words point at them, the other words byte-equal |

Notes on the controller's rulings:

- R7: check 5 counts strong definitions only. The 10 weak/weak symbols are listed under check 5. Two of them
  (`g_cpuid_ecx1`, `g_cpuid_edx_ext`) are in neither link (`--gc-sections`). For the other 8, check 2 shows that ref
  takes the definition from `recomp_0000.o` and new from `runtime.o`, with equal size, section and initial bytes.
- R9: the five `--undefined=` roots in `final.args` (today's `--require-defined`) are defined in both ELFs (check 2).
- TLS offsets are compared as the code encodes them. Every TLS relocation in `runtime.o` (6,334 in 591 functions) is
  found in both ELFs and its instruction decoded, so `.tdata`'s 8-byte alignment in new is shown to change nothing.
- `.eh_frame`: the 0x1e0 bytes are FDE padding. 1,928 FDEs carry different trailing `DW_CFA_nop` padding and have equal
  CFA programs. The CIE count is 5 in both and each link has one terminator, so the size difference is not from
  dropped duplicate CIEs or per-input terminators.

- R14 (check 6): the tag sets differ (ref RELA/RELASZ/RELAENT/BIND_NOW; new FLAGS/PREINIT_ARRAY(SZ)/GNU_HASH). That
  is allowed only because the set of tags `__nx_dynamic` compares against is exactly RELA/RELASZ/RELR/RELRSZ in both
  ELFs (an empty set fails); DT_RELR/RELRSZ equal `.relr.dyn`'s address and size in both and neither has a non-empty
  `.rela.dyn` (ref's RELASZ is 0); there is no RELA relocation for new to repeat; neither ELF has a PLT, PLT tags or a
  JUMP_SLOT relocation, so BIND_NOW's absence changes nothing; and the pre-init arrays are both 0 bytes.
- Check 10 (fix round 1): the derived `switch.ld` changes only where things go, so every boundary symbol is compared by
  what it marks: an output section's start or end (plus offset), the end rounded up to a power of two (`__argdata__`,
  `ALIGN(0x1000)` after `.main.tls`), or a place in an input section (assembler labels). The MOD0 header
  (`__nx_mod0`, 0x70 bytes, layout from libounce's `switch_crt0.o` relocations) is read as written: each PREL32 word
  must point at its symbol, and the two links' targets must be the same place.

Things the comparison found that matter beyond the gate:

- GNU ld's stub section is laid out for more veneers than it builds. Its map prints `.text.stub` as 0x1f48 bytes (500
  veneers), but its opening `b` jumps 0x2ee8 bytes and the next input starts there; the 0xfa0 bytes after the last
  veneer are zero. The padding walk found this gap. The tool counts those bytes as the stub section's only when the
  branch covers them and they are all zero.

- The new ELF has no DWARF. `runtime.o` is built with `--strip-debug`, as rt/ always was, and the game objects carry
  none. The reference's debug info came from the old kit's unstripped `nx_*.o`. Crash addresses still resolve through
  the symbol table and the map.
- ld.lld keeps 446 dead LSDAs (0x35b1 bytes of `.gcc_except_table`) that GNU ld drops, and drops 805 unreferenced
  strings and 151 unreferenced constants that GNU ld keeps. Together, new has 0x2908 bytes less read-only data.

## The tool's report

Verdict: **PASS**

- new linker: ld.lld; 836 game objects
- maps: ref gnu, new lld

#### Check 1: alloc sections: sizes: PASS

- .text: ref 0x89a4a70, new 0x89a1b90
- .init: ref 0x38, new 0x38
- .fini: ref 0x38, new 0x38
- .plt: ref 0x0, new 0x0
- .nx-module-name: ref 0x16, new 0x16
- .relr.dyn: ref 0x6b10, new 0x6b10
- .gnu.hash: ref -, new 0x1c
- .hash: ref 0x18, new 0x10
- .dynsym: ref 0x48, new 0x18
- .dynstr: ref 0x1, new 0x1
- .rodata: ref 0x6e55e0, new 0x6df6f8
- .tls.align: ref 0x8, new 0x8
- .gcc_except_table: ref 0x28369, new 0x2b949
- .eh_frame_hdr: ref -, new 0x0 (empty)
- .eh_frame: ref 0x297a30, new 0x297850 (check 9 accounts for it)
- .preinit_array: ref -, new 0x0 (empty)
- .note.gnu.build-id: ref 0x24, new 0x24
- .init_array: ref 0x400, new 0x400
- .fini_array: ref 0x400, new 0x400
- .data.rel.ro: ref 0x18c898, new 0x18c8a0
- .dynamic: ref 0x150, new 0x150
- .got: ref 0xba60, new 0xba58
- .got.plt: ref 0x18, new 0x0
- .data: ref 0x215b0, new 0x215b0
- .tdata: ref 0x18, new 0x18
- .tbss: ref 0x578, new 0x578
- .bss: ref 0x2b56b60, new 0x2b56b60
- .main.tls: ref 0x598, new 0x598

Allowed differences:

- .text 0x89a4a70 -> 0x89a1b90: 99083 live input sections the same (name and size); linker-made code: ref .text.stub 0x1f48 (500 veneers), new .text.thunk 0x20 (8 thunks): range-extension branches for calls over 128 MB, placed by each linker's layout (checks 3 and 4 follow them to their targets); stub space GNU ld laid out for stubs it then did not build: ref: .text.stub at 0x7ee4718: 0x2ee8 bytes laid out (its opening branch jumps over them), 0x1f48 built, the 0xfa0 after the last stub all zero; alignment padding 0x10cdec -> 0x10cdd4, every gap smaller than the alignment of the input after it
- .gnu.hash - -> 0x1c: ld.lld also writes a GNU hash table of .dynsym; nothing reads it
- .hash 0x18 -> 0x10: the SysV hash table of .dynsym, sized by it
- .dynsym 0x48 -> 0x18: GNU ld exports the .text and .data section symbols, ld.lld none; nothing binds dynamic symbols (no dynamic linker; __nx_dynamic reads only RELA/RELR)
- .rodata 0x6e55e0 -> 0x6df6f8: 7858 live input sections the same (name and size); merged constant pools 0x12f1cd -> 0x1292ad bytes: every constant of new's is in ref's; ref's extra ones (cst16 72 of 202, cst32 5 of 40, cst4 30 of 148, cst8 44 of 263, str1 805 of 39171) are pieces no live code refers to: ld.lld's --gc-sections drops a mergeable section's unreferenced pieces one by one, GNU ld keeps a live mergeable section whole; alignment padding 0x416b -> 0x41a3, every gap smaller than the alignment of the input after it
- .gcc_except_table 0x28369 -> 0x2b949: 3540 live input sections the same (name and size); new holds 446 LSDAs (0x35b1 bytes) no FDE points into (dead: --gc-sections dropped their functions and FDEs; ld.lld keeps an ungrouped .gcc_except_table, GNU ld drops it with its function); alignment padding 0x155 -> 0x184, every gap smaller than the alignment of the input after it
- .eh_frame_hdr: present and empty in only one link
- .preinit_array: present and empty in only one link
- .data.rel.ro 0x18c898 -> 0x18c8a0: 4901 live input sections the same (name and size); alignment padding 0x280 -> 0x288, every gap smaller than the alignment of the input after it
- .got 0xba60 -> 0xba58: the same 5963 slot targets; GNU ld's GOT[0] holds _DYNAMIC (5964 slots), ld.lld reserves no such slot (nothing reads it: no dynamic linker)
- .got.plt 0x18 -> 0x0: there is no PLT; GNU ld reserves .got.plt's three header words regardless, ld.lld does not

#### Check 2: defined function and object symbols: PASS

- ref 123154 defined function/object symbols, new 122605
- --undefined=main: defined in ref True, in new True
- --undefined=ff7l_text_input_root: defined in ref True, in new True
- --undefined=ff7_dsound_suspend: defined in ref True, in new True
- --undefined=ff7r_ffnx_audio_suspend: defined in ref True, in new True
- --undefined=ff7_current_mode: defined in ref True, in new True
- weak g_backedges: ref from recomp_0000.o (.bss, 4 bytes), new from runtime.o (.bss, 4 bytes): initial bytes equal (00000000)
- weak g_cpuid_ecx1: in neither link (--gc-sections)
- weak g_cpuid_edx1: ref from recomp_0000.o (.data, 4 bytes), new from runtime.o (.data, 4 bytes): initial bytes equal (ffffffff)
- weak g_cpuid_edx_ext: in neither link (--gc-sections)
- weak g_flag_a: ref from recomp_0000.o (.bss, 4 bytes), new from runtime.o (.bss, 4 bytes): initial bytes equal (00000000)
- weak g_flag_b: ref from recomp_0000.o (.bss, 4 bytes), new from runtime.o (.bss, 4 bytes): initial bytes equal (00000000)
- weak g_flag_cf: ref from recomp_0000.o (.bss, 4 bytes), new from runtime.o (.bss, 4 bytes): initial bytes equal (00000000)
- weak g_flag_k: ref from recomp_0000.o (.bss, 4 bytes), new from runtime.o (.bss, 4 bytes): initial bytes equal (00000000)
- weak g_st_i64: ref from recomp_0000.o (.bss, 64 bytes), new from runtime.o (.bss, 64 bytes): initial bytes equal (0000000000000000)
- weak recomp_yield_hook: ref from recomp_0000.o (.bss, 8 bytes), new from runtime.o (.bss, 8 bytes): initial bytes equal (0000000000000000)
- relocated pointers (RELR): ref 112954, new 112954
- every relocated pointer has the same place (symbol+offset, or section+offset) and target
- .preinit_array: 0 entries in ref, 0 in new, same order
- .init_array: 128 entries in ref, 128 in new, same order
- .fini_array: 128 entries in ref, 128 in new, same order

Allowed differences:

- linker-made branch veneers: 500 GNU ld `*_veneer` symbols only in ref, 8 ld.lld `__AArch64*Thunk_*` only in new
- 57 local (or hidden) symbols in merged constant pools only in ref (anon.854856b2224557cf71478ac600cfc9cf.1.llvm.7182490877092412033, anon.48b23a4f6d7853c191d6f328bce5b8e4.146.llvm.1158840298789913751, anon.81d4d3a99dccf6a43539c701f265d770.33.llvm.3974250885332924935): with -X ld.lld discards local symbols in SHF_MERGE sections (symbol table only; the constants are compared in check 1)
- 251 hidden global/weak symbols are local in new: ld.lld's output makes hidden symbols local (the binding of a hidden symbol has no meaning outside the link)
- g_backedges: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_cpuid_edx1: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_flag_a: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_flag_b: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_flag_cf: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_flag_k: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- g_st_i64: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs
- recomp_yield_hook: defined from recomp_0000.o in ref, runtime.o in new (runtime.o now precedes the game objects, so its weak copy wins); same size, section and initial bytes: only the address differs

#### Check 3: the exit path's code, normalised: PASS

- __appExit: 1 definition(s), 26 instructions, identical
- __libnx_exit: 1 definition(s), 26 instructions, identical
- __wrap__exit: 1 definition(s), 39 instructions, identical
- __wrap_abort: 1 definition(s), 21 instructions, identical
- __wrap_exit: 1 definition(s), 20 instructions, identical
- __wrap_pthread_create: 1 definition(s), 33 instructions, identical
- __wrap_threadClose: 1 definition(s), 16 instructions, identical
- __wrap_threadCreate: 1 definition(s), 116 instructions, identical
- _exit: 1 definition(s), 8 instructions, identical
- abort: 1 definition(s), 6 instructions, identical
- callers: 1 definition(s), 54 instructions, identical
- decide: 1 definition(s), 307 instructions, identical
- ended_now: 1 definition(s), 7 instructions, identical
- exit: 1 definition(s), 13 instructions, identical
- join_left: 1 definition(s), 8 instructions, identical
- join_one: 1 definition(s), 6 instructions, identical
- kind_text: 1 definition(s), 14 instructions, identical
- leave_off_main: 1 definition(s), 29 instructions, identical
- main: 1 definition(s), 536 instructions, identical
- module_offset: 1 definition(s), 19 instructions, identical
- nx_exit_before_release: 1 definition(s), 25 instructions, identical
- nx_exit_decide_at_log_close: 1 definition(s), 18 instructions, identical
- nx_exit_hold_watchdog: 1 definition(s), 9 instructions, identical
- nx_exit_mark_detached: 1 definition(s), 19 instructions, identical
- nx_exit_pending: 1 definition(s), 9 instructions, identical
- nx_exit_reap_detached: 1 definition(s), 14 instructions, identical
- nx_exit_request_next: 1 definition(s), 12 instructions, identical
- nx_exit_set_game_thread: 1 definition(s), 4 instructions, identical
- nx_exit_set_mode: 1 definition(s), 24 instructions, identical
- nx_exit_set_nextload_note: 1 definition(s), 22 instructions, identical
- nx_exit_teardown: 1 definition(s), 105 instructions, identical
- nx_exit_teardown_begin: 1 definition(s), 12 instructions, identical
- nx_exit_teardown_end: 1 definition(s), 11 instructions, identical
- nx_exit_teardown_overdue: 1 definition(s), 14 instructions, identical
- nx_exit_thread_count: 1 definition(s), 7 instructions, identical
- nx_exit_thread_stacks: 1 definition(s), 49 instructions, identical
- park: 1 definition(s), 72 instructions, identical
- set_next_load: 1 definition(s), 123 instructions, identical
- step_release_window: 1 definition(s), 5 instructions, identical
- step_restore_heap: 1 definition(s), 5 instructions, identical
- thread_state: 1 definition(s), 32 instructions, identical
- userAppExit: 1 definition(s), 10 instructions, identical
- 42 of 42 functions identical

Allowed differences:

- __appExit (ref): GOT load of __nx_gpu_exit; GOT load of __nx_win_exit; GOT load of userAppExit; via __userAppExit_veneer
- __appExit (new): adrp+add as nop+adr
- __libnx_exit (ref): GOT load of __nx_gpu_exit; GOT load of __nx_win_exit; GOT load of _gsvSyncExit; via ____nx_exit_veneer
- __libnx_exit (new): adrp+add as nop+adr
- __wrap__exit (ref): via ___exit_veneer; via __svcExitProcess_veneer
- __wrap_abort (ref): via __abort_veneer
- __wrap_pthread_create (ref): add #0 as nop; via ____aarch64_read_tp_veneer; via __pthread_create_veneer
- __wrap_threadClose (ref): via __threadClose_veneer
- __wrap_threadCreate (ref): add #0 as nop; via ____aarch64_read_tp_veneer; via __svcGetThreadId_veneer; via __threadCreate_veneer
- _exit (ref): GOT load of __syscall_exit
- _exit (new): adrp+add as nop+adr
- abort (ref): via ____wrap__exit_veneer
- callers (ref): via __svcQueryMemory_veneer
- decide (ref): via __svcWaitSynchronization_veneer
- exit (ref): GOT load of __stdio_exit_handler; via ____call_exitprocs_veneer
- join_one (ref): via __pthread_join_veneer
- kind_text (ref): via __snprintf_veneer
- leave_off_main (ref): via __snprintf_veneer; via __threadGetCurHandle_veneer
- main (ref): GOT load of nx_exit_teardown_end; via ____errno_veneer; via __appletMainLoop_veneer; via __fclose_veneer; via __fopen_veneer; via __fread_veneer; via __getenv_veneer; via __mkdir_veneer; via __remove_veneer; via __snprintf_veneer; via __stat_veneer; via __strcmp_veneer; via __strcspn_veneer; via __strlen_veneer; via __svcExitProcess_veneer; via __svcSleepThread_veneer; via __threadStart_veneer; via __threadWaitForExit_veneer; via __time_veneer
- main (new): adrp+add as nop+adr
- module_offset (ref): via __svcQueryMemory_veneer
- nx_exit_before_release (ref): via __svcExitProcess_veneer
- nx_exit_reap_detached (new): adrp+add as nop+adr
- nx_exit_set_mode (ref): via __snprintf_veneer
- nx_exit_set_nextload_note (ref): via __snprintf_veneer
- nx_exit_teardown (ref): via __svcWaitSynchronization_veneer; via __threadGetCurHandle_veneer
- park (ref): via __svcExitProcess_veneer; via __svcSleepThread_veneer; via __threadExit_veneer; via __threadGetCurHandle_veneer
- set_next_load (ref): via ____errno_veneer; via __envHasNextLoad_veneer; via __envSetNextLoad_veneer; via __fclose_veneer; via __fflush_veneer; via __fileno_veneer; via __fopen_veneer; via __fputs_veneer; via __fsync_veneer; via __remove_veneer; via __time_veneer
- thread_state (ref): via __svcGetThreadId_veneer; via __svcWaitSynchronization_veneer
- userAppExit (ref): via __appletUnlockExit_veneer

#### Check 4: the wrap resolutions: PASS

- ref: 1375896 b/bl in .text scanned
- ref: bl _exit from __wrap__exit (via veneer)
- ref: bl abort from __wrap_abort (via veneer)
- ref: bl exit from __wrap_exit
- ref: bl pthread_create from __wrap_pthread_create (via veneer)
- ref: bl threadClose from __wrap_threadClose (via veneer)
- ref: bl threadCreate from __wrap_threadCreate (via veneer)
- new: 1375904 b/bl in .text scanned
- new: bl _exit from __wrap__exit
- new: bl abort from __wrap_abort
- new: bl exit from __wrap_exit
- new: bl pthread_create from __wrap_pthread_create
- new: bl threadClose from __wrap_threadClose
- new: bl threadCreate from __wrap_threadCreate
- the same b/bl sites (caller, target) in both: exit 1, _exit 1, abort 1, threadCreate 1, threadClose 1, pthread_create 1, __wrap_exit 13, __wrap__exit 5, __wrap_abort 559, __wrap_threadCreate 5, __wrap_threadClose 7, __wrap_pthread_create 12
- 836 game objects: 0 reference one of the six

#### Check 5: no symbol strongly defined by both a game object and runtime.o: PASS

- runtime.o defines 77797 global/weak symbols, the 836 game objects 25278; 10 in both, 0 strong in both

Allowed differences:

- g_backedges: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_cpuid_ecx1: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_cpuid_edx1: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_cpuid_edx_ext: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_flag_a: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_flag_b: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_flag_cf: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_flag_k: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- g_st_i64: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)
- recomp_yield_hook: weak in runtime.o, weak in the game objects (as in today's link; check 2 compares the definition each link picked)

#### Check 6: .nx-module-name and the DT_ tags: PASS

- .nx-module-name: ref 000000000d0000006666372d7265636f6d702d6e7800, new 000000000d0000006666372d7265636f6d702d6e7800
- ref tags: INIT, FINI, INIT_ARRAY, INIT_ARRAYSZ, FINI_ARRAY, FINI_ARRAYSZ, HASH, STRTAB, SYMTAB, STRSZ, SYMENT, DEBUG, RELA, RELASZ, RELAENT, BIND_NOW, FLAGS_1, RELR, RELRSZ, RELRENT
- new tags: FLAGS, FLAGS_1, DEBUG, RELR, RELRSZ, RELRENT, SYMTAB, SYMENT, STRTAB, STRSZ, GNU_HASH, HASH, PREINIT_ARRAY, PREINIT_ARRAYSZ, INIT_ARRAY, INIT_ARRAYSZ, FINI_ARRAY, FINI_ARRAYSZ, INIT, FINI
- ref: __nx_dynamic (crt0's relocation, the only reader of .dynamic) compares against RELA, RELASZ, RELRSZ, RELR
- new: __nx_dynamic (crt0's relocation, the only reader of .dynamic) compares against RELA, RELASZ, RELRSZ, RELR
- ref: DT_RELA/DT_RELASZ absent (or size 0); .rela.dyn absent or empty
- ref: DT_RELR/DT_RELRSZ 0x89a5018/0x6b10; .relr.dyn 0x89a5018/0x6b10
- new: DT_RELA/DT_RELASZ absent (or size 0); .rela.dyn absent or empty
- new: DT_RELR/DT_RELRSZ 0x89a2018/0x6b10; .relr.dyn 0x89a2018/0x6b10
- ref .rela.dyn: 0 relocations; new relocates 0 of them (same place, same target, by RELR or RELA)
- ref: PLT sections with contents none; PLT tags none; JUMP_SLOT relocations 0
- new: PLT sections with contents none; PLT tags none; JUMP_SLOT relocations 0
- pre-init array (__preinit_array_end - __preinit_array_start): ref 0x0, new 0x0; new's DT_PREINIT_ARRAYSZ 0x0

Allowed differences:

- DT_ tags only in ref: RELA, RELASZ, RELAENT, BIND_NOW; only in new: FLAGS, PREINIT_ARRAY, PREINIT_ARRAYSZ, GNU_HASH (R14): __nx_dynamic reads exactly RELA/RELASZ/RELR/RELRSZ; in both links they point at the real .rela.dyn/.relr.dyn; every ref RELA relocation is RELATIVE and new makes it too; there is no PLT or JUMP_SLOT relocation in either (BIND_NOW changes nothing); the pre-init arrays are the same size

#### Check 7: TLS: PASS

- ref: .tdata 0x18 align 16, .tbss 0x578 align 16; TLS block at 0x950b5b0, 0x598 bytes, alignment 16; PT_TLS none; __tls_align (.tls.align) 16; 52 STT_TLS symbols
- new: .tdata 0x18 align 8, .tbss 0x578 align 16; TLS block at 0x95065b0, 0x598 bytes, alignment 16; PT_TLS memsz 0x598 filesz 0x18 align 0x10; __tls_align (.tls.align) 16; 52 STT_TLS symbols
- ref: no PT_TLS (GNU ld needs none; offsets come from .tdata's start)
- .tdata's initial contents (relocated words by target): mi_thread_locals_empty, _mi_theap_empty, _mi_theap_empty
- the 52 STT_TLS symbols have the same values and sizes (_TLS_MODULE_BASE_, GNU ld's, aside)
- runtime.o: 6334 TLS relocations in 591 functions; functions in neither link (--gc-sections): 165
- 2997 TP-relative offsets for 26 TLS symbols, the same in both: _ZGVZN12_GLOBAL__N_1L10copy_rangeEP7__sFILEmjS1_RmE3buf 0x150, _ZGVZN5guest7bouncesEvE1v 0x128, _ZL15g_redirect_skip 0x11c, _ZN12_GLOBAL__N_1L12t_last_errorE 0x148, _ZN4bgfxL13s_threadIndexE 0x14c, _ZZN12_GLOBAL__N_1L10copy_rangeEP7__sFILEmjS1_RmE3buf 0x158, _ZZN5guest7bouncesEvE1v 0x130, __mi_slot_fast 0x180, __mi_theap_cached 0x18, __mi_theap_default 0x20, __mi_thread_locals 0x10, __nx_dev_path_buf 0x188, call_once_context 0x170, fsdev_last_result 0x58c, g_bsdErrno 0x5a0, g_bsdResult 0x5a4, g_fsPriority 0x59c, g_last_error 0x120, g_ms 0x60, g_no_mods 0x118, g_resolverCancelHandle 0x594, g_resolverDisableServiceDiscovery 0x590, g_resolverResult 0x598, t_pending 0x30, t_pending_callers 0x38, t_pending_start 0x58

Allowed differences:

- .tdata sh_addralign 16 -> 8: its inputs ask for 8; GNU ld raises the section to the TLS block's alignment, ld.lld gives the block its alignment through PT_TLS p_align. The block's start alignment, size and alignment, the runtime's __tls_align and every encoded offset (below) are the same
- a PT_TLS program header in new only (derived switch.ld: ld.lld requires one); it covers .tdata+.tbss exactly; the NRO packs only the PT_LOADs

#### Check 8: tests/nx/test_exit_path_guard.py on the new ELF: PASS

- exit-path guard: __wrap_ symbols _exit, abort, exit, pthread_create, threadClose, threadCreate (nx_exit.c's only)

#### Check 9: .eh_frame: the terminator, the registration, the CIEs and FDEs: PASS

- ref: .eh_frame at 0x90b9518, 0x297a30 bytes: 5 CIEs, 77698 FDEs, zero terminators at ['0x297a2c']
- ref: frame_dummy passes 0x90b9518 to __register_frame_info; __EH_FRAME_BEGIN__ 0x90b9518
- new: .eh_frame at 0x90b3bd0, 0x297850 bytes: 5 CIEs, 77698 FDEs, zero terminators at ['0x29784c']
- new: frame_dummy passes 0x90b3bd0 to __register_frame_info; __EH_FRAME_BEGIN__ 0x90b3bd0
- the 77698 FDEs are the same (function, range, CFA program without padding, CIE, LSDA call-site table), and the CIEs are the same

Allowed differences:

- .eh_frame 0x297a30 -> 0x297850 (-0x1e0): FDE lengths -0x1e0 (trailing DW_CFA_nop padding only, which the unwinder skips: 1928 FDEs are padded differently, their CFA programs are equal), CIEs +0x0, terminators +0x0

#### Check 10: the linker script's boundary symbols and the MOD0 header: PASS

- _DYNAMIC: ref 0x94de098, new 0x94d90a0: .dynamic start + 0x0
- __bss_start__: ref 0x950b600, new 0x9506600: .bss start + 0x0
- __bss_end__: ref 0xc0626f8, new 0xc05d6f8: .main.tls end - 0x0
- __relro_start: ref 0x9351000, new 0x934c000: .init_array start + 0x0
- __data_start: ref 0x94ea000, new 0x94e5000: .data start + 0x0
- __got_start__: ref 0x94de1e8, new 0x94d91f0: .got start + 0x0
- __got_end__: ref 0x94e9c60, new 0x94e4c48: .got.plt end - 0x0
- __eh_frame_hdr_start: ref 0x90b9511, new 0x90b3bc9: .gcc_except_table end - 0x0
- __eh_frame_hdr_end: ref 0x90b9511, new 0x90b3bc9: .gcc_except_table end - 0x0
- __tdata_lma: ref 0x950b5b0, new 0x95065b0: .tdata start + 0x0
- __tdata_lma_end: ref 0x950b5c8, new 0x95065c8: .tdata end - 0x0
- __tls_start: ref 0xc062160, new 0xc05d160: .main.tls start + 0x0
- __tls_end: ref 0xc0626f8, new 0xc05d6f8: .main.tls end - 0x0
- __tls_align: ref 0x90911a0, new 0x9088278: .tls.align start + 0x0
- __preinit_array_start: ref 0x9351000, new 0x934c000: .init_array start + 0x0
- __preinit_array_end: ref 0x9351000, new 0x934c000: .init_array start + 0x0
- __init_array_start: ref 0x9351000, new 0x934c000: .init_array start + 0x0
- __init_array_end: ref 0x9351400, new 0x934c400: .fini_array start + 0x0
- __fini_array_start: ref 0x9351400, new 0x934c400: .fini_array start + 0x0
- __fini_array_end: ref 0x9351800, new 0x934c800: .data.rel.ro start + 0x0
- __argdata__: ref 0xc063000, new 0xc05e000: .main.tls end rounded up to 0x1000
- __start__: ref 0x0, new 0x0: .text start + 0x0
- the other NOTYPE symbols both links define: 83 names, every one at the same place (11 by a section edge, 78 by an input section's place)
- MOD0 header: ref at 0xf0, new at 0xf0, 0x70 bytes
- MOD0 +0x4 -> _DYNAMIC: ref 0x94de098, new 0x94d90a0: .dynamic start + 0x0
- MOD0 +0x8 -> __bss_start__: ref 0x950b600, new 0x9506600: .bss start + 0x0
- MOD0 +0xc -> __bss_end__: ref 0xc0626f8, new 0xc05d6f8: .main.tls end - 0x0
- MOD0 +0x10 -> __eh_frame_hdr_start: ref 0x90b9511, new 0x90b3bc9: .gcc_except_table end - 0x0
- MOD0 +0x14 -> __eh_frame_hdr_end: ref 0x90b9511, new 0x90b3bc9: .gcc_except_table end - 0x0
- MOD0 +0x20 -> __got_start__: ref 0x94de1e8, new 0x94d91f0: .got start + 0x0
- MOD0 +0x24 -> __got_end__: ref 0x94e9c60, new 0x94e4c48: .got.plt end - 0x0
- MOD0 +0x2c -> __relro_start: ref 0x9351000, new 0x934c000: .init_array start + 0x0
- MOD0 +0x30 -> __data_start: ref 0x94ea000, new 0x94e5000: .data start + 0x0
- MOD0 +0x50 -> __tdata_lma: ref 0x950b5b0, new 0x95065b0: .tdata start + 0x0
- MOD0 +0x54 -> __tdata_lma_end: ref 0x950b5c8, new 0x95065c8: .tdata end - 0x0
- MOD0 +0x5c -> __tls_start: ref 0xc062160, new 0xc05d160: .main.tls start + 0x0
- MOD0 +0x60 -> __tls_end: ref 0xc0626f8, new 0xc05d6f8: .main.tls end - 0x0
- MOD0 +0x68 -> __tls_align: ref 0x90911a0, new 0x9088278: .tls.align start + 0x0
- every other header word (magics, constants) the same bytes
