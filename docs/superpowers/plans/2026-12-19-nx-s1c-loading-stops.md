# ff7-recomp-nx S1c: Loading Stops (Path Index, Up-front Mod Extraction, Buffered Reads) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Remove the game-thread file work behind the big stops at loading boundaries on Switch 1.
- Field transitions take 320–600 ms.
- Battle entry takes 766–835 ms:
  - 363–883 path lookups for 142–209 ms;
  - 478–1453 reads of about 1 KB for 81–188 ms.
- A first spell takes about 330 ms (500–930 reads of about 350 B).
- With mods, a first-use `.iro` extraction takes up to 640 ms in one frame.

There are three owner-approved levers. All are generic: they work for any mod set with no per-mod work.

**Architecture:**
- **Lever 3, buffered reads (Task 1).** One host helper, `ff7_files_read_buffer(FILE*)`, gives every read-only stream a `setvbuf` buffer. The size comes from `FF7_READ_BUF_KB`; 0 keeps today's stdio.
  - The game's opens call it through a new pcrecomp hook in `CreateFileA` and `hle_file_reopen`.
  - FFNx's opens (the LGPs, field chunks, textures, its disk files) call it inside `ffnx_fopen` (our `win32_compat.cpp`), so no FFNx patch is needed.
  - `.iro` archives get a 64 KB buffer: a whole-entry read becomes about 24 card reads instead of about 1500.
- **Lever 1, the path index (Tasks 2–4).** A pure C module, `src/hle/ff7_path_index.c`.
  - It holds a case-folded, lazily listed tree of the game folder and the mod cache.
  - It answers "missing" and "real spelling" from memory. It never answers "exists" for content or attributes: an open or stat of a file that exists still goes to the card.
  - It is consulted by:
    - `match_component` (stat per component and directory scan);
    - FFNx's `fopen`/`stat`/`access` wrappers (`direct/`, `mods/Textures` and chunk probes);
    - the game's `CreateFileA` read-only opens (pcrecomp hook).
  - Every write path updates it.
- **Lever 2, up-front extraction (Tasks 5–7).**
  - Each mod's cache folder gets a stamp (`.ff7r-stamp`: the archive's size and mtime). A trusted folder answers `materialize` from the index, with no stat.
  - A new `ff7_mods_prepare` extracts what first use would extract:
    - every entry the active profile can redirect to;
    - compressed entries first, then smallest first;
    - within a budget, with progress and cancel.
  - The launcher runs it as a Play step. Default on (2 GB) on Switch 1, off on Switch 2.

**Order:** 1 (Q-S1c-3), 2, 3, 4 (Q-S1c-4), 5, 6, 7 (Q-S1c-5), 8. Each task is committed and tested on its own. Each lever's console check is queued at its last task. The tester can run them through the day.

**Prerequisite:** the perf2 measurement build is committed. That is the `FF7_PERF` hitch line, `nx: perf: hitch ...` (src/nx/nx_perf.h:238-247). It sits uncommitted in the tree today: pcrecomp's `hle_open_probe`, FFNx nx-0022, bgfx nx-0006. Its Q-S1c-2 hitch lines are the "before" numbers. If Q-S1c-2 has not run, Task 1's card records the baseline with `FF7_READ_BUF_KB=0` and `FF7_PATH_INDEX=0`.

**Tech Stack:** C11/C++20 on devkitA64 (libnx for Switch 1, libounce for Switch 2), newlib stdio, the Mac host harnesses (`tools/test_paths.sh`, `tools/test_mods.sh`, `tools/test_launcher.sh`, `tools/run_headless_mac.sh`), pytest.

**Spec:** `.superpowers/sdd/s1c/analysis-q-s1c-1.md` §8 (Loading stops: §8.4 the opens, §8.6 the levers, §8.7 the hitch line), `.superpowers/sdd/s1c/survey.md` §4, the S1c ledger `.superpowers/sdd/s1c/progress.md` (APPROVAL 2026-12-19: levers 1–3), `docs/superpowers/specs/2026-12-16-nx-switch1-design.md` §6.4.

## Builder's calls made in this plan (Zak can overrule)

- **D1. The index remembers only absence and spelling.**
  - A path it holds as present is still opened or stat'ed for real, so a stale positive costs nothing beyond today's behaviour.
  - Only "this file is missing" and "this folder entry is spelt X" are answered from memory.
  - So the failure mode to guard is a stale negative (Review Focus 1).
- **D2. Writes update the index precisely where the writer knows what it did.** That covers created file, created folder and removed. Any other write drops the parent folder's listing, which is re-listed lazily.
- **D3. Matching is case-insensitive ASCII. A name with a byte ≥ 0x80, a `.`/`..` component or `//` gets "unknown".** Unknown falls through to the card, so the index never claims a non-ASCII name is missing. The filesystem's case behaviour is detected once at init.
  - On a case-insensitive filesystem (Horizon FAT/exFAT, APFS), a name with any case-insensitive match is returned as written, as today's exact-spelling stat does.
  - On a case-sensitive one, the as-written name is returned only on an exact match; otherwise the real spelling is returned (today's scan).
  - Either way the mapped paths stay byte-identical to today's. Task 3's A/B diff pins this.
- **D4. Buffers come from stdio's `setvbuf`, not a custom cache.**
  - FFNx calls `fstat(_fileno(fd))` (FFNx file.cpp:368, :614; win32_compat.cpp:361), so a cookie FILE is out.
  - Only pure read modes (`r`, `rb`) get a buffer. `rb+` saves keep stdio's default.
  - The size is picked by the console A/B, because a seek plus a small read costs one full-buffer refill.
- **D5. Preparation runs at Play, in the launcher, not at install.** Only Play knows the active folders and options. A matching `.ff7r-prepared` plan hash makes later Plays instant.
- **D6. What gets prepared, and in what order:**
  - **The set:** for each key, overrides in priority order up to and including the first unconditional one, since conditions are run-time. Keys under `flevel.lgp/` take every override, because `ff7_mods_redirect_nth` (#122) falls back to lower mods.
  - **The order:** compressed entries (LZS/LZMA) first, then stored length ascending.
  - **The budget:** min(setting, free space − 1 GB, 0.8 × the cache limit when set).
  - Compressed entries over 64 MB are left to first use, to bound memory.
- **D7. Cache folders without a stamp keep today's per-file stat in game.** Prepare empties and refills them once: a one-time re-extraction for existing users, with progress shown.
- **D8. Considered and rejected:**
  - A virtual FILE over the `.iro`: FFmpeg, vgmstream and toml's ifstream need real paths, and FFNx needs `fileno`.
  - A packed cache file format: the same path-based consumers.
  - Extracting every entry by default: Echo-S alone is 4.3 GB.
  - Install-time extraction: the active set is unknown at install.
  - A background in-game extractor: it would need extraction moved out from under `g.lock`, which `ff7_mods_redirect` holds (mods.cpp:1531). This is a possible follow-up if Q-S1c-5 still shows first-use extractions for entries beyond the budget.
- **D9. Per console:**
  - The index and the buffers are shared: they only remove card access, at about 1–3 MB of memory.
  - Prepare's default is Switch 1 on, Switch 2 off: it costs up-front time and card space. The setting is visible on both.

## Global Constraints

- **Worktree:** the `switch1` worktree, branch `switch1`. Commits are local, have plain messages with no attribution trailers, and use explicit `git add <paths>`. Never touch `nx` or the main checkout.
- **External code only through patches:**
  - pcrecomp changes only through new `patches/pcrecomp/nx-NNNN-<slug>.patch` files, exported as in the S1b plan: setup.sh's identity, `git -C external/pcrecomp diff --binary HEAD~1 > ...`, checked with `cmp`.
  - Next free numbers: check `command ls patches/pcrecomp patches/ffnx` after perf2 lands. Expected pcrecomp `nx-0012`, `nx-0013`; FFNx needs no patch in this plan.
- **No lift or compile cache-key change.** No task touches:
  - `external/pcrecomp/runtime/recomp32/*.h` or `src/host/portable_guest.h` (these feed COMPILEVERSION: tools/nx/make_kit.py:713-717);
  - `compile.args`;
  - `tools/run_lift.py`, `config/*.txt`, or pcrecomp's `tools/` (these feed LIFTVERSION).

  Each task's check step runs `git diff --name-only HEAD~1 -- external/pcrecomp/runtime/recomp32 src/host/portable_guest.h config tools/run_lift.py external/pcrecomp/tools` (expected: empty) and greps its pcrecomp patch for `runtime/recomp32` (expected: none). `win32hle.h` is not in the kit's `include/`.
- **The console exit path:**
  - no code after the atexit handlers;
  - no new `--wrap` (`tests/nx/test_exit_path_guard.py`);
  - no IPC session held across `__appExit`;
  - function-local statics constant-initialised and trivially destructible.
  - The index's mutex is `PTHREAD_MUTEX_INITIALIZER`. Its nodes are malloc'd and never freed. The knobs are globals initialised to -1.
  - No new thread in the game except a boot-time cache pre-list that joins before returning, as `read_dirs_ahead` does (mods.cpp:120-157).
  - The launcher's prepare job polls `shutdown_requested()` (`src/launcher/core/cancel.hpp`), as `ModLibrary::warm` does.
- **Switch 1 CPU: A57 only.** The objdump scan of the Switch 1 ELF prints 0 (S1b Global Constraints).
- **The Switch 2 build does not regress:** after each task touching shared code, `bash tools/nx/build_switch2.sh --game` links, and `bash tools/nx_check.sh --fast` passes.
- **Resources:** builds through `tools/caps.sh`; one heavy job at a time (`pgrep -fl 'ninja|cmake|clang'` first); never search `/` or mounted volumes.
- **Console checks are queued, never blocking.** Cards go in `docs/NX_CONSOLE_QUEUE.md` with screen-during-load and dock/HOME notes. `FF7_PERF=1` in `config/env.txt` gives the hitch lines. Switch 1 FTP is `$FF7NX_CONSOLE`.
- **No silent fallbacks:** each knob, refusal, cap or budget stop logs one line.

## Review Focus

1. **A file created during the run, by a writer that does not notify the index, is later reported missing.** This is the stale negative.
   - Expected: every write-capable call site under the indexed roots notifies, or is allow-listed with a reason by `tests/nx/test_path_index_writers.py` (Task 3).
   - `FF7_PATH_INDEX=0` is the off switch.
   - Pinned by `test_index_notify_*` and the guard test.
2. **The mapped paths change spelling** (case, the as-written name) with the index on, which breaks save-state paths. Expected: the `[path]` lines of index-on and index-off runs are identical (Task 3's `tools/nx/path_trace_diff.py`).
3. **Seek plus small reads through a buffer return wrong bytes or a wrong `ftell`.** Expected: `test_files_random_access` compares 10,000 random seek/read/tell operations against memory, for buffers 0, 1, 16 and 64 KB.
4. **A mod archive replaced under the same name between runs.** Expected: the stamp mismatches, the folder is untrusted in game (today's mtime rule) and wiped by Prepare. No stale entry is ever served. Pinned by `test_mods_stamp_mismatch_untrusted` and `test_prepare_wipes_stale_folder`.
5. **The size-limit eviction deletes a prepared file during play.** Expected: the index forgets it, the next open re-extracts it, and `.ff7r-prepared` is removed so the next Play refills. Pinned by `test_mods_evict_notifies_index`.
6. **Prepare is cancelled (B, HOME, exit) or the card fills up.** Expected: no `.part` is left, no marker is written for a cancelled run, the game starts, and the next Play resumes. Pinned by `test_prepare_cancel` and `test_prepare_space_stop`.
7. **Switch 2:** the index and buffers are on, Prepare is off. Expected: boot to the title, and no `reads` or `map` time worse than before on one Switch 2 boot (Q-S1c-4 part C).

---

### Task 1: Read buffers for the game's read-only files (lever 3) [shared]

**Files:**
- Create: `src/hle/ff7_files.c`, `src/hle/ff7_files.h`: the knob, the buffer helper, the boot line, and the hook install.
- Modify: `external/pcrecomp/runtime/win32hle/kernel32_ext.c`:
  - `k_CreateFileA` at :76-96: after a successful `fopen`, call `hle_file_opened(f, mode)` when set;
  - `hle_file_reopen` at :51-62: the same after its `fopen` at :57.
- Modify: `external/pcrecomp/runtime/win32hle/win32hle.h`: declare the hook. Export both as `patches/pcrecomp/nx-0012-file-opened-hook.patch`.
- Modify: `src/ffnx_port/win32_compat.cpp:319`: `ffnx_fopen` calls `ff7_files_read_buffer(f)` when `f` and the mode is read-only. This covers FFNx's `open_lgp_file` (external/FFNx/src/ff7/file.cpp:42-56), `open_file` (:496-500), the chunk probes (:726), `ff7r_disk_file_reopen` (:406) and texture opens.
- Modify: `src/hle/ff7_hle.c` `ff7_hle_register`: `ff7_files_install()`.
- Modify: `src/mods/iro.cpp` `IroArchive::open` (:72): `std::setvbuf(f_, nullptr, _IOFBF, 64 * 1024)` right after `fopen`.
- Modify: `cmake/ff7core.cmake` (add `ff7_files.c` beside `ff7_paths.c` at :107), `tools/test_paths.sh`.
- Test: `tests/hle/test_files.c` (new).

**Interfaces:**

```c
/* src/hle/ff7_files.h */
/* FF7_READ_BUF_KB (env, read once at the first call): the stdio buffer, in bytes, a read-only game file gets. Unset: the
 * default (16 KB until Q-S1c-3 decides); "0": none (stdio's own, as before); 1..1024 KB; anything else: the default,
 * with one "[ff7] files: FF7_READ_BUF_KB=<v> ignored" line. */
size_t ff7_files_read_buf_bytes(void);
/* 1 for a pure read mode ("r", "rb", "rt"): no '+', 'w' or 'a'. */
int ff7_files_read_only_mode(const char *mode);
/* setvbuf(f, NULL, _IOFBF, size) on a read-only stream right after its fopen (before any I/O); a no-op for size 0 or a
 * write mode. stdio owns the buffer (freed at fclose). */
void ff7_files_read_buffer(FILE *f, const char *mode);
/* ff7_hle_register: sets pcrecomp's hle_file_opened (release store) and logs once:
 * "[ff7] files: read buffer <N> KB (FF7_READ_BUF_KB); stdio's own <B> B, st_blksize <S>" (B, S: from a probe FILE on
 * ff7_en.exe; B from fp->_bf._size on newlib and BSD, "?" elsewhere). */
void ff7_files_install(void);
```

```c
/* pcrecomp win32hle.h (nx-0012): a host's hook on every file the HLE opens (CreateFileA, hle_file_reopen), right after
 * its fopen succeeded, before any I/O; NULL by default (one load and a branch). */
extern void (*hle_file_opened)(FILE *f, const char *mode);
```

- [ ] **Step 1: Write the failing tests** (`tests/hle/test_files.c`, built by `tools/test_paths.sh` against the real libc):
  - `test_files_knob`: unset → 16384; `"0"` → 0; `"64"` → 65536; `"4096"` and `"x"` → default, with one stderr line each (captured as `check_failure_logs` does in tests/hle/test_paths.c:46-65).
  - `test_files_read_only_mode`: `r`, `rb`, `rt` → 1; `rb+`, `r+b`, `wb`, `w+b`, `a`, `ab+` → 0.
  - `test_files_random_access`: a 1 MB temp file of pseudo-random bytes. For buffer sizes 0, 1, 16 and 64 KB, 10,000 operations with a fixed seed:
    - `fseek` (SET/CUR/END) then `fread` of 1 B–96 KB;
    - interleaved `ftell`;
    - reads across the buffer edge and past EOF.

    Every byte and every `ftell` equals the in-memory model. Also a `fseek(f, 0, SEEK_END)`/`ftell`/`fseek(back)` GetFileSize sequence (kernel32_ext.c:130-136).
- [ ] **Step 2: Run them.** `bash tools/test_paths.sh`. Expected: compile FAIL (no `ff7_files.h`).
- [ ] **Step 3: Implement** the interfaces.
  - The pcrecomp hunk mirrors `hle_open_probe`'s pattern: an acquire load, then the call.
  - In `k_CreateFileA`, call only on the first `fopen`'s success, with its `mode`. The `wb+` fallback at :93 is a write mode.
  - Export `nx-0012` and check it with `cmp`.
- [ ] **Step 4: Run the tests.** `bash tools/test_paths.sh` (expected: `test_files: N passed, 0 failed` and the existing path lines `ok`), `bash tools/run_pcrecomp_selftests.sh` (expected: PASS; the kernel32_ext selftest round-trips a file), `bash tools/test_mods.sh` (expected: PASS).
- [ ] **Step 5: Mac runs.**
  - `bash tools/build_headless_mac.sh --ffnx`, then `bash tools/run_headless_mac.sh --ffnx --m3 field`, `--m3 savestate` and `--m3 savestate_resume`. Expected: PASS, and the log has one `[ff7] files: read buffer 16 KB` line.
  - `FF7_PERF=1 FF7_READ_BUF_KB=0` and then `=16` on `--m3 field`: the boot window's `reads` count is the same in both. Mac times are not evidence.
- [ ] **Step 6: Check.** `bash tools/nx_check.sh --fast`; `bash tools/nx/build_switch1.sh --game` with the A57 scan printing 0; `bash tools/nx/build_switch2.sh --game`; the cache-key `git diff --name-only` is empty.
- [ ] **Step 7: Commit** `src/hle/ff7_files.[ch] src/ffnx_port/win32_compat.cpp src/hle/ff7_hle.c src/mods/iro.cpp cmake/ff7core.cmake tools/test_paths.sh tests/hle/test_files.c patches/pcrecomp/nx-0012-file-opened-hook.patch` with "nx: read-only game files and .iro archives read through a stdio buffer (FF7_READ_BUF_KB, 0 = as before)".
- [ ] **Step 8: Queue Q-S1c-3 (Switch 1, handheld, no mods, about 15 min, three short boots).**
  - Env: `FF7_PERF=1` plus `FF7_READ_BUF_KB=0`, then `16`, then `64`, one per boot.
  - Each boot: load the same save before a fixed fight, go through 2 field transitions, enter the battle, cast one spell not cast before in that boot, and leave.
  - Screen during loads: black fades as usual. Docking and HOME are safe outside loads.
  - Read:
    - the boot window's mode-3 `reads n/MB/ms`: 155,859 reads, 371 ms before;
    - each hitch line's `reads n/MB/ms`.
  - Expected: n the same; ms at 16 KB about ≤ 40 at battle entry (81–188 before) and ≤ 20 for the first spell (44–78); boot reads ≤ 60 ms. If 64 KB beats 16, Task 8 sets the default.
  - Also record the `[ff7] files:` line: stdio's own size and `st_blksize`. The inference is 1024 and 0, which explains why a seek drops the buffer.

### Task 2: The path index module (pure, tested, not yet used) [shared]

**Files:**
- Create: `src/hle/ff7_path_index.c`, `src/hle/ff7_path_index.h`.
- Create: `tests/hle/test_path_index.c`. It uses a fake filesystem through the ops table, with call counters, and also runs on real temp folders.
- Modify: `tools/test_paths.sh` (build and run it), `cmake/ff7core.cmake`, `tools/test_mods.sh`, `tools/test_launcher.sh:82` (MODC), `tools/build_launcher_mac.sh:93`, `tools/hext_manifest.sh`. Each links `ff7_paths.c` or `mods.cpp`, which call the index from Task 3 on.

**Interfaces:**

```c
/* src/hle/ff7_path_index.h - an in-memory index of the game folder and the mod cache (S1c lever 1). Off until
 * ff7_pathindex_init; then thread-safe (one mutex, innermost: it never calls out while held, and lists folders with it
 * released). Answers only "missing" and "the real spelling"; a present file is still opened and stat'ed for real. */
enum { FF7PI_UNKNOWN = 0, FF7PI_ABSENT = 1, FF7PI_FILE = 2, FF7PI_DIR = 3 };
typedef struct ff7pi_fs {                 /* tests swap these; NULL = libc */
    void *(*opendir)(const char *);        /* DIR* */
    int (*readdir)(void *d, char *name, size_t n, int *type);   /* 1 entry, 0 end; type FF7PI_FILE/DIR/UNKNOWN */
    void (*closedir)(void *d);
    int (*stat_is_dir)(const char *path);  /* 1 dir, 0 other, -1 missing (case probe and DT_UNKNOWN) */
} ff7pi_fs;
/* on: 0 leaves it off (FF7_PATH_INDEX=0); root: the game folder, absolute (getcwd after ff7_boot's chdir). Probes the
 * filesystem's case behaviour once ("<root>/" + the root's last component upper-cased). Logs one line:
 * "[paths] index on: <root> (case-insensitive|case-sensitive), cap <N> KB" or "[paths] index off (FF7_PATH_INDEX=0)". */
void ff7_pathindex_init(int on, const char *root, const ff7pi_fs *fs);
void ff7_pathindex_add_root(const char *dir);        /* the mod cache (absolute or relative to the game folder) */
int ff7_pathindex_on(void);
/* A whole path (absolute, or relative to the game folder; '/' or '\\'): FF7PI_ABSENT when a component is missing (no
 * case-insensitive match in a listed folder, or a file used as a folder); FILE/DIR when present; UNKNOWN outside the
 * roots, for a name with a byte >= 0x80 or a "." / ".." / empty component, over the memory cap, or off. */
int ff7_pathindex_lookup(const char *path);
/* One component in a folder (the mapper's match_component): out gets the spelling the mapper must use (D3); returns
 * FILE/DIR/ABSENT/UNKNOWN. dir "" or "." = the game folder. */
int ff7_pathindex_component(const char *dir, const char *name, char *out, size_t n);
/* Writes: what the writer knows it did (D2). Paths as above; outside the roots: ignored. */
enum { FF7PI_CREATED_FILE, FF7PI_CREATED_DIR, FF7PI_REMOVED, FF7PI_CHANGED };
void ff7_pathindex_note(const char *path, int what);
/* Lists dir now, if not listed (the mod cache pre-list); 1 listed, 0 not (missing, over the cap, off). */
int ff7_pathindex_list(const char *dir);
/* FF7_PERF and tests: listings made and their total time (ticks), absences answered, entries held, bytes held. */
typedef struct ff7pi_stats { uint64_t lists, list_ticks, absent, entries, bytes; } ff7pi_stats;
void ff7_pathindex_stats(ff7pi_stats *s);
```

- **Data:**
  - a folder node per absolute lower-cased path, in an open-addressed hash table;
  - each node: `listed`, `gen` (bumped by every note), and entries in readdir order with a lower-cased hash for lookup. A duplicate that differs only in case keeps the first seen.
  - Children are created lazily. `DT_LNK`/`DT_UNKNOWN` entries are typed by descending into them: `opendir` succeeds → DIR, fails → FILE. The Mac headless run's `data` is a symlink (tools/run_headless_mac.sh:162).
- **Listing:** with the lock released (read into a scratch array), then re-locked. The listing is installed only if `gen` is unchanged; otherwise one retry, then the folder is left unlisted (UNKNOWN).
- **Cap:** `FF7_PATH_INDEX_MAX_KB`, default 8192. Over it, new folders stay unlisted (UNKNOWN), with one `[paths] index cap reached` line.

- [ ] **Step 1: Write the failing tests** (`test_path_index.c`, fake filesystem with counters):
  - `test_index_absent_from_memory`: `direct/` missing at the root → `lookup("<root>/direct/char/x.hrc")` is ABSENT. One root listing in total over 1000 such lookups (counter), and no stat.
  - `test_index_component_spelling`:
    - case-insensitive filesystem: `component(".", "DATA")` gives `DATA`, as written;
    - case-sensitive filesystem: gives `data`, the real spelling;
    - exact match: as written on both.
  - `test_index_unknown`: outside the roots, a non-ASCII name, `..`, off, and over the cap all give UNKNOWN.
  - `test_index_notify_created`: a listed `save/` without `save00.ff7` is ABSENT; after `note(CREATED_FILE)` it is FILE with no new listing. `CREATED_DIR` then a lookup under it lists the new folder.
  - `test_index_notify_removed_and_changed`: `REMOVED` gives ABSENT; `CHANGED` re-lists the parent once on the next lookup.
  - `test_index_race`: a note that lands while a listing is unlocked (the fake readdir calls `note` mid-listing) is not lost. The listing is discarded or retried, and the lookup sees the note.
  - `test_index_symlink_dir`: on a real temp folder, a symlinked folder is DIR and its files are found.
  - `test_index_threads`: 8 threads × 10,000 mixed lookups and notes on a real temp tree. Results stay consistent, with no crash under `-fsanitize=thread` when the host clang has it (else ASan).
  - `test_index_cap`: a tiny cap leaves new folders UNKNOWN, with one log line.
- [ ] **Step 2: Run.** `bash tools/test_paths.sh`. Expected: compile FAIL.
- [ ] **Step 3: Implement.** Only constant-initialised statics.
- [ ] **Step 4: Run** `bash tools/test_paths.sh`. Expected: `test_path_index: N passed, 0 failed`. Also `bash tools/test_mods.sh` and `bash tools/test_launcher.sh`: they still link, PASS.
- [ ] **Step 5: Check** with `bash tools/nx_check.sh --fast` and `bash tools/nx/build_switch1.sh --core`. Expected: pass.
- [ ] **Step 6: Commit** the files above with "nx: an in-memory index of the game folder and the mod cache (missing files and real spellings), not used yet".

### Task 3: The mapper and FFNx's file calls use the index; writes notify; the writer guard [shared]

**Files:**
- Modify `src/host/ff7_boot.c:138-153`: after `chdir`, `ff7_pathindex_init(getenv FF7_PATH_INDEX != "0", getcwd, NULL)` before `ff7_mods_load`.
- Modify `src/hle/ff7_paths.c`:
  - `match_component` (:39-60): when `ff7_pathindex_component` answers FILE/DIR/ABSENT, use it, with no stat and no scan. On UNKNOWN, today's code runs.
  - `ff7_set_guest_cwd` (:78): an ABSENT answer skips the stat.
- Modify `src/ffnx_port/win32_compat.cpp`:
  - `ffnx_fopen`/`ffnx_stat`/`ffnx_access` (:319-321): after `host_path`, a read-only fopen, a stat or an access of an ABSENT path returns NULL/-1 with `errno = ENOENT`, with no call to the card. A write-mode `fopen` that succeeds notes `CREATED_FILE`.
  - `MoveFileExA` (:292-296): REMOVED from, CREATED_FILE to.
  - `DeleteFileA`, `CreateDirectoryA` (:349-351).
- Modify `src/hle/ff7_kernel32.c:291-304`: `k_CreateDirectoryA` (CREATED_DIR), `k_DeleteFileA` (REMOVED), `k_MoveFileA` (REMOVED + CREATED_FILE).
- Modify the perf counts (after perf2): `src/host/ff7_perf.h/.c` gain `FF7R_PERF_FILE_ABSENT` (count) and `FF7R_PERF_FILE_LIST` (count/ms, from `ff7pi_stats` deltas per frame). `src/nx/nx_perf.h/.c` gain `NX_PERF_F_ABSENT`/`NX_PERF_F_LIST` and `absent n list n/ms` in the hitch `files:` line. Also `tools/nx/perf_report.py`.
- Create `tests/nx/test_path_index_writers.py` (guard) and `tools/nx/path_trace_diff.py`.
- Test: `tests/nx/test_nx_perf.c`, `tests/nx/test_perf_report.py`, `tests/hle/test_paths.c`.

**Interfaces:**
- `tools/nx/path_trace_diff.py LOG_A LOG_B`:
  - takes each log's `[path] ` lines;
  - replaces the run's game folder, taken from the `[ff7] guest arena ..., game dir <X>` line (ff7_boot.c:184), with `<game>`;
  - compares them as multisets.

  Exit 0 when they are equal; otherwise exit 1 and print the first 20 differences.
- The guard test scans `src/` and `external/FFNx/src` (FF7 files; `ff8` is skipped) for write-capable calls:
  - `std::ofstream`, `std::filesystem::(create_directory|create_directories|remove|remove_all|rename|copy|copy_file)`;
  - unmacro'd `_mkdir(`, `rename(`, `remove(`, `unlink(`, `mkdir(`;
  - `fopen(` with a literal `w`/`a`/`+` mode outside FFNx's macro'd units.

  It asserts that the set of `file:function` hits equals an allow-list, each entry with its reason:
  - "notifies": win32_compat, ff7_kernel32, mods.cpp `materialize`/`mkdirs`/`evict_cache`/`prune_cache` (Task 5);
  - "outside the roots": ff7_savestate.c (savestates/), nx_log.c (logs/), modanims.bin, modfix/;
  - "off on NX": FFNx saveload.cpp:57 `_mkdir` (texture dumps, `save_textures`); lighting.cpp:741 (dev tools); common.cpp:728 (steam_appid.txt; Steam builds); redirect.cpp:89 (Steam userdata cache).

  A new hit fails the test with its location.

- [ ] **Step 1: Write the failing tests:**
  - `test_paths.c`: with an index over the stub filesystem, `hle_host_path("data\\battle\\RTAA.P")` gives today's string and calls stat 0 times (counter).
  - `test_nx_perf.c`: the hitch text holds `absent 3 list 1/2.0`.
  - `test_perf_report.py` parses it.
  - `test_path_index_writers.py` passes on the allow-list. It fails if a fixture line with `std::ofstream` is added to a temp copy.
- [ ] **Step 2: Run** `bash tools/test_paths.sh` and `"$PY" -m pytest tests/nx/test_path_index_writers.py tests/nx/test_perf_report.py -v`. Expected: FAIL.
- [ ] **Step 3: Implement** the changes above.
- [ ] **Step 4: Run the tests.** Same commands, plus `bash tools/test_nx_pure.sh`. Expected: PASS.
- [ ] **Step 5: The A/B on the Mac.**
  1. `FF7_PATH_TRACE=1 FF7_PATH_INDEX=0 bash tools/run_headless_mac.sh --ffnx --m3 field` → log A.
  2. `FF7_PATH_TRACE=1 bash tools/run_headless_mac.sh --ffnx --m3 field` → log B.
  3. `"$PY" -I tools/nx/path_trace_diff.py logs/headless-mac-A.log logs/headless-mac-B.log`. Expected: exit 0.
  4. The same for `--m3 mods`. Then `--m3 savestate`, `--m3 savestate_resume`, `--m3 quickmenu` and `--ffnx --time-cycle`. Expected: PASS.
  5. `FF7_PERF=1` on `--m3 field`. Expected: the first field load's hitch or window shows `absent` > 0, and fopen/stat `fail` near 0.
- [ ] **Step 6: Check.** `bash tools/nx_check.sh --fast`, `bash tools/nx/build_switch1.sh --game` with the A57 scan at 0, `bash tools/nx/build_switch2.sh --game`, and the cache-key diff empty.
- [ ] **Step 7: Commit** with "nx: path mapping and FFNx's fopen/stat/access answer missing files from the path index (FF7_PATH_INDEX=0: off); every write notifies it; a guard pins the writers".

### Task 4: The game's CreateFileA asks the index (pcrecomp hook) [shared]

**Files:**
- Modify `external/pcrecomp/runtime/win32hle/kernel32_ext.c`:
  - `k_CreateFileA` (:76-96): with `disp` 3 (open-existing) and a read-only mode, if `hle_path_absent(host)` → INVALID_HANDLE with no `fopen`. After a successful open in a write mode, or with `disp` 1, 2, 4 or 5, call `hle_path_changed(host, 0)`.
  - `k_WritePrivateProfileStringA` (:200-206): after its `fopen(file, "a")`, `hle_path_changed(file, 0)`.
- Modify `external/pcrecomp/runtime/win32hle/win32hle.h`. Export as `patches/pcrecomp/nx-0013-path-index-hooks.patch`.
- Modify `src/hle/ff7_files.c` `ff7_files_install`: set both hooks. `absent` = `ff7_pathindex_lookup(p) == FF7PI_ABSENT`; `changed` = `ff7_pathindex_note(p, FF7PI_CREATED_FILE)`.
- Modify `tests/nx/test_path_index_writers.py`'s allow-list (kernel32_ext.c: "notifies").

**Interfaces:**

```c
/* pcrecomp win32hle.h (nx-0013): the host's path index. NULL by default. */
extern int (*hle_path_absent)(const char *host);          /* 1: the host knows host does not exist */
extern void (*hle_path_changed)(const char *host, int how); /* after the HLE created or wrote host (how: 0 a file) */
```

- [ ] **Step 1: Write the failing test.** Extend pcrecomp's `kernel32_ext_selftest.c` through the patch: with `hle_path_absent` returning 1 for one name, `CreateFileA(name, GENERIC_READ, ..., 3)` returns INVALID_HANDLE and `fopen` is not called (a counting hook). With disposition 2 it creates the file, and `hle_path_changed` is called once.
- [ ] **Step 2: Run** `bash tools/run_pcrecomp_selftests.sh`. Expected: FAIL.
- [ ] **Step 3: Implement**, export `nx-0013`, and check it with `cmp`.
- [ ] **Step 4: Run** the selftests (PASS), Task 3's A/B diff on `--m3 field` and `--m3 savestate_resume` (exit 0), and `bash tools/nx_check.sh --fast`.
- [ ] **Step 5: Check** the Switch 1 and Switch 2 game builds, the A57 scan, and the cache-key diff.
- [ ] **Step 6: Commit** with "nx: the game's CreateFileA skips opening files the path index knows are missing; its writes notify the index".
- [ ] **Step 7: Queue Q-S1c-4 (Switch 1, handheld, about 20 min).**
  - Part A: no mods, `FF7_PERF=1`, two boots on the save of Q-S1c-3: `FF7_PATH_INDEX=0`, then unset. Each boot: 4 field transitions, 1 battle entry, 1 first spell, 1 menu save (game/save writes). Then load that save from the title (the index must see the new save).
  - Part B: Echo-S + Day Night, same route, index on.
  - Part C: Switch 2, one boot, index on, no mods: boot to the title and one transition.
  - Read the hitch lines. Expected at battle entry:
    - `map` ms from 142–209 down to ≤ 20;
    - `scan` 0;
    - `fopen (fail n)` and `stat (fail n)` from hundreds to ≤ 5, with `absent` in the hundreds;
    - `list` ≤ 15 listings, ≤ 30 ms in the first battle and 0 in later ones;
    - the frame about 150–200 ms shorter (766–835 → about 600).
  - Field transitions: fail counts about 0. If the unmeasured failed fopens cost, the unattributed time falls.
  - Part A's menu save must load. Any "could not open" in FFNx.log that is absent with the index off is a stale negative: stop and report.

### Task 5: The mod cache through the index (stamps, no per-open stat) [shared]

**Files:**
- Modify `src/mods/mods.cpp`:
  - `struct Mod` (:207-216): add `bool cache_trusted`.
  - `ff7_mods_load` (:1333-1381): for each archive mod, read `<cache>/<cache_dir>/.ff7r-stamp`:
    - it matches the archive (`ff7r-modcache 1`, size, mtime) → trusted;
    - the folder is missing → `mkdirs`, write the stamp, note it, trusted;
    - otherwise → untrusted, with one line naming the mod.

    Then `ff7_pathindex_add_root(g.cache)`, and pre-list the trusted folders in parallel (the `read_dirs_ahead` pattern, :120-157, feeding `ff7_pathindex_list`). Log `[mods] cache index: <F> folders, <N> files listed in <T> ms`.
  - `materialize` (:481-522): when trusted and `ff7_pathindex_lookup(out) == FF7PI_FILE`, return without a stat (cache use is recorded with `cl.files`' size when a limit is set). After the rename, `note(out, CREATED_FILE)`.
  - `mkdirs` (:68-79): note `CREATED_DIR` per folder made.
  - `evict_cache` (:391-422): `note(REMOVED)` after `std::remove`, and remove that mod folder's `.ff7r-prepared` once.
  - `prune_cache` (:343-357): note `REMOVED` per folder.
- Marker names are never archive entries: entries whose key is `.ff7r-stamp` or `.ff7r-prepared` are skipped with a line.
- Test: `tests/mods/test_mods.cpp`, `tests/mods/make_test_mods.py` (fixture: an archive with stored, LZS and LZMA entries).

- [ ] **Step 1: Write the failing tests** (`test_mods.cpp`; the index on over the test's temp cache):
  - `test_mods_fresh_cache_trusted`: the first load writes the stamp. A second open of an extracted entry makes no stat (a counting `stat_is_dir`/fs hook plus the `FF7_PERF`-less counter in `ff7pi_stats`).
  - `test_mods_stamp_mismatch_untrusted`: touch the archive (mtime + 1). The next load logs the untrusted line, and `materialize` re-extracts an entry older than the archive (today's rule).
  - `test_mods_evict_notifies_index`: with `FF7_MODCACHE_LIMIT_BYTES` small and `FF7_MODS_PRUNE_SYNC=1`, an evicted file looks up ABSENT, is re-extracted on the next redirect, and `.ff7r-prepared` is gone.
  - `test_mods_marker_names_skipped`.
- [ ] **Step 2: Run** `bash tools/test_mods.sh`. Expected: FAIL.
- [ ] **Step 3: Implement.** Lock order: `g.lock` → `cl.lock` → the index lock (innermost; it never calls back).
- [ ] **Step 4: Run** `bash tools/test_mods.sh` (PASS), `bash tools/test_launcher.sh` (PASS; the launcher's `ff7_mods_load` runs with the index off), and `bash tools/run_headless_mac.sh --ffnx --m3 mods` (PASS, plus Task 3's A/B diff exit 0).
- [ ] **Step 5: Check** nx_check fast, both game builds, the A57 scan, the cache-key diff, and the guard test's allow-list updated.
- [ ] **Step 6: Commit** with "nx: mod cache folders carry a stamp; a trusted folder's files are found in the path index without a stat; extraction, eviction and pruning notify it".

### Task 6: Up-front extraction core (`ff7_mods_prepare`) [shared code]

**Files:**
- Modify `src/mods/mods.h`, `src/mods/mods.cpp`:
  - the planner (D6);
  - `extract_entry(m, entry, out, cancel)`, shared with `materialize`: stored entries are streamed in 1 MB chunks; compressed ones go through `IroArchive::read`;
  - the markers;
  - `ff7_mods_prepare`.
- Modify `src/mods/iro.hpp/.cpp`: `bool IroArchive::copy_stored(const Entry&, std::FILE *out, const std::function<bool()> &cancelled)`.
- Test: `tests/mods/test_mods.cpp`, `tests/mods/make_test_mods.py`.

**Interfaces:**

```c
/* mods.h: after ff7_mods_load. Extracts into the cache what first use would extract (D6), within the budget, so the
 * game never extracts in a frame. Single-threaded; the caller's thread. */
typedef struct ff7_mods_prepare_progress { unsigned files_done, files_total; unsigned long long bytes_done, bytes_total;
                                           const char *mod; } ff7_mods_prepare_progress;
typedef struct ff7_mods_prepare_opts {
    unsigned long long budget_bytes;      /* the setting's bytes (Task 7); 0: plan and report only */
    unsigned long long reserve_bytes;     /* free space kept (default 1 GiB; statvfs on the cache) */
    int (*cancelled)(void *ctx);          /* polled between entries and every 1 MB */
    void (*progress)(const ff7_mods_prepare_progress *p, void *ctx);   /* at most every 250 ms, and at the end */
    void *ctx;
} ff7_mods_prepare_opts;
typedef struct ff7_mods_prepare_result {
    unsigned mods, planned, present, extracted, over_budget, too_big, failed;
    unsigned long long bytes_extracted; int cancelled, space_stop, wiped; long long ms;
} ff7_mods_prepare_result;
int ff7_mods_prepare(const ff7_mods_prepare_opts *o, ff7_mods_prepare_result *r);   /* 0, or -1 (no mods loaded) */
```

- **Per archive mod:**
  1. The stamp. A mismatched or missing stamp with the folder present → `remove_tree` the folder (counted in `wiped`; one line), then write a new stamp.
  2. The plan. A hash of the chosen entry names, budget share and format version. If it matches `.ff7r-prepared`, skip the mod (fast path: one small read).
  3. Otherwise, list the folder, extract the missing planned entries in order (each as `.part`, then rename, as `materialize` at :504-515), and write `.ff7r-prepared`. Not written when cancelled.
- **Budget:** shared across mods in the profile's order. Compressed entries over 64 MB count as `too_big`.
- **Log:** one line per run: `[mods] prepare: <mods> mod(s), <planned> files planned, <present> present, <extracted> extracted (<MB>), <over_budget> over the budget, <too_big> left to first use, <ms> ms[, cancelled][, stopped: card nearly full]`.

- [ ] **Step 1: Write the failing tests** (`test_mods.cpp`):
  - `test_prepare_plan_order`: compressed entries first, then by size. Shadowed unconditional entries are excluded. Conditional ones are included until the first unconditional one. `flevel.lgp/*` takes all.
  - `test_prepare_covers_redirect`: for every variable state the fixture's `7thHeaven.var` allows, every path `ff7_mods_redirect` and `_nth(…, 1)` return is among the prepared files.
  - `test_prepare_budget`: a budget of 3 small entries extracts exactly those, `over_budget` counts the rest, and a second run is the fast path (0 extracted, 0 listings).
  - `test_prepare_wipes_stale_folder`.
  - `test_prepare_cancel`: cancel after 2 entries → no `.part`, no `.ff7r-prepared`; the next run extracts the rest.
  - `test_prepare_space_stop`: `reserve_bytes` above free space → `space_stop` 1, 0 extracted, one line.
  - `test_prepare_stored_streaming`: a 40 MB stored entry is extracted byte-identical.
- [ ] **Step 2: Run** `bash tools/test_mods.sh`. Expected: FAIL.
- [ ] **Step 3: Implement.** `materialize` keeps its behaviour, now through `extract_entry`.
- [ ] **Step 4: Run** `bash tools/test_mods.sh`, `bash tools/test_launcher.sh` and `bash tools/run_headless_mac.sh --ffnx --m3 mods`. Expected: PASS.
- [ ] **Step 5: Check** nx_check fast, both game builds, and the cache-key diff.
- [ ] **Step 6: Commit** with "nx: ff7_mods_prepare extracts what first use would, within a budget (compressed first, then smallest)".

### Task 7: Play prepares the mods, with progress (launcher) [default on: Switch 1 only]

**Files:**
- Modify `src/launcher/core/console.hpp`: `ConsoleTraits` gains `int prepare_mb_default` (Switch 1: 2048; Switch 2: 0).
- Modify `src/launcher/core/settings.cpp` (`modcache_prepare_mb`, `'i'`, default -1 = the console's) and `settings_rows.cpp` (a "Mod cache" row, "Prepare mods before playing": Off / 512 MB / 2 GB / 8 GB / Everything; its note: "Unpacks mod files before the game starts so it doesn't stop to unpack them while you play. The first time can take a few minutes, and it uses space on the SD card.").
- Modify `src/launcher/core/play.hpp/.cpp`: `write_engine_files` gains a step `"prepare"` after `"modcache"` (:184). It is skipped, with a log line, when the setting resolves to 0, when no mod is on, or when `modcache_clear_on_close` is on. It calls `ff7_mods_load(profile, p.modcache())` under `overlay_mutex()` (mod_info.cpp), then `ff7_mods_prepare`.
- Add a `prepare_progress` callback parameter (`std::function<void(const ff7_mods_prepare_progress&)>`) and a cancel flag.
- Modify `src/launcher/ui/app.cpp` `write_and_commit` (:210-267): the "Preparing" toast becomes a dialog, updated with `brls::sync` at most 4 times a second: "Preparing mods: 312 of 1,840 files (0.4 of 2.0 GB)". B means "Skip": it sets the cancel flag. Inputs stay blocked otherwise. On cancel or finish, Play goes on.
- Test: `tests/launcher/test_play.cpp`, `tests/launcher/test_settings.cpp`, `tests/launcher/test_console_traits.py`.

- [ ] **Step 1: Write the failing tests:**
  - `TEST(engine_files_prepare_step)`: the trace order is `load, refresh, profile, ffnx_toml, modcache, prepare, quickboot, ...`. With one test `.iro` on and the default on Switch 1 (`FF7L_SWITCH1=1` build of the test), the mod's cache folder holds `.ff7r-prepared`.
  - `TEST(engine_files_prepare_off_switch2)`: the default on Switch 2 → no files extracted, and the log says `launcher: Play: mods not prepared (setting off)`.
  - `TEST(engine_files_prepare_clear_on_close)`: skipped, with its line.
  - `TEST(engine_files_prepare_cancel)`: the cancel flag set at the first progress → Play's files are still written, and it returns true.
  - `test_console_traits.py`: `prepare_mb_default` is 2048 and 0.
- [ ] **Step 2: Run** `bash tools/test_launcher.sh` and `"$PY" -m pytest tests/launcher/test_console_traits.py -v`. Expected: FAIL.
- [ ] **Step 3: Implement.** The dialog uses `ui_util.hpp`'s dialog helpers. The job polls `shutdown_requested()` with the cancel flag (exit path).
- [ ] **Step 4: Run the tests** (PASS). Then `bash tools/build_launcher_mac.sh` and a desktop Play with a test `.iro`: the dialog counts up, B skips.
- [ ] **Step 5: Check** nx_check fast, both game builds (the launcher is in the NRO), and the A57 scan.
- [ ] **Step 6: Commit** with "nx: Play prepares the enabled mods' files with progress (Settings > Mod cache; on by default on Switch 1)".
- [ ] **Step 7: Queue Q-S1c-5 (Switch 1, handheld, Echo-S + Day Night, `FF7_PERF=1`, about 25 min).**
  1. Press Play. The new dialog counts up, possibly for several minutes; HOME is safe and docking is safe. Note the total time and the `[mods] prepare:` line in the launcher log.
  2. Play the route of Q-S1c-4 part B, plus a voiced scene and the opening-music field.
  3. Quit to the launcher and press Play again. Expected: the dialog is gone within about 1 s (the fast path).
  - Read the hitch lines. Expected:
    - `mod stat` 0/0 (before: 63 for 110 ms in one window);
    - `extract` 0 in play windows, except entries over the budget or too big. Those appear in the `[mods] prepare:` counts.
    - No single frame like RE:418 (646 ms). The 135–174 ms "interpreter" spikes at RE:106/200 are gone.
  - Also record the card's free space before and after (Album or the launcher's cache Size).

### Task 8: Results in; defaults decided

**Files:** `src/hle/ff7_files.c` (the default buffer size), `docs/NX_CONSOLE_QUEUE.md`, `.superpowers/sdd/s1c/progress.md`, `docs/NX_NOTES.md` (a "Loading stops" section: the knobs `FF7_READ_BUF_KB`, `FF7_PATH_INDEX`, `FF7_PATH_INDEX_MAX_KB`, the markers, the Prepare policy).

- [ ] **Step 1:** From Q-S1c-3, set the default `FF7_READ_BUF_KB` to the size with the lowest battle-entry plus first-spell `reads` ms with no boot regression. Update `test_files_knob`'s expected default.
- [ ] **Step 2:** From Q-S1c-4/5, record the before/after table per stop kind (field transition, battle entry, first spell, Echo-S first use) in the ledger. If field transitions are still over about 300 ms, the next lever is §8.6 #5 (CPU boost on black frames) or the unattributed CPU. That is Zak's call.
- [ ] **Step 3:** `bash tools/nx_check.sh --fast`, then commit with "nx: S1c loading-stop results; read buffer default <N> KB".

### Critical Files for Implementation
- src/hle/ff7_paths.c
- src/ffnx_port/win32_compat.cpp
- external/pcrecomp/runtime/win32hle/kernel32_ext.c (through `patches/pcrecomp/nx-0012`, `nx-0013`)
- src/mods/mods.cpp (with `src/mods/iro.cpp`)
- src/launcher/core/play.cpp (with `src/launcher/ui/app.cpp`)

---

## Addendum (2026-12-19, after Q-S1c-2; `.superpowers/sdd/s1c/analysis-q-s1c-2.md`)

Q-S1c-2 measured the stops directly. Failed file opens dominate every loading stop: 98% of fopen calls inside
gameplay hitches failed (about 13.5k per run, 0.52-0.56 ms each), mostly FFNx probing `direct/<lgp>`, `mods/Textures`
and `hext/ff7` folders that do not exist on the card. Battle entry is 1.19-1.40 s over three frames; the "first spell
~330 ms" of the earlier plan is the battle entry's third frame (real first casts are 50-81 ms without mods). Skipping
glFinish gives no frame gain on its own: FFNx's per-frame vertex/index buffer update then stalls instead (bgfx GL never
orphans, `_discard=false`). The tasks below join the plan; their order is **0, 1, 2-4, 9, 10, 11, 5-7, 8**.

### Task 0: Skip probes into folders that do not exist [shared]

At FFNx/mod start-up, check once whether `direct_mode_path`, `mod_path` (and its per-kind subfolders FFNx probes),
`override_path` and the hext folders exist under the game folder; for each that does not, skip that probe family
entirely (no fopen/stat into it) for the run, with one log line per family (`[paths] probe skipped: <family> (<dir> not
present)`). A folder that exists keeps today's behaviour. **"Exists" includes the mod overlay:** mods apply at path mapping (`ff7_mods_redirect`, src/hle/ff7_paths.c `host_path`), so an active mod can supply `direct/<lgp>/...` or `mods/Textures/...` files with no folder on the card. A family is skipped only when neither the card nor any active mod has a file under its prefix: add `int ff7_mods_has_prefix(const char *rel_prefix)` to src/mods/mods.h (case-insensitive, against the loaded mods' file lists), decided after `ff7_mods_load`. Decide per probe prefix at the granularity the probes vary (for example per `direct/<lgp name>`), not one switch for all of `direct/`. The pure test covers: no folder and no mod (skipped), folder only, mod only (both kept). Re-check after anything in the run that can create one
(none known on the console; the guard in Task 3 covers writers later). Where the probes live: FFNx `ff7/file.cpp`
(`lgp_open_file` and friends, `direct_mode_path`), FFNx's texture/mod-path lookups (`mods/Textures`), the hext lookup
(`hext/ff7`, src/host/ff7_hext.cpp / FFNx). Changes to FFNx go through a new `patches/ffnx/nx-0023-...` patch. Tests:
a pure test of the existence decision; the headless Mac run with and without `direct/` present gives identical mapped
paths (`[path]` lines) and the probe-skipped lines; FF7_PERF hitch lines show failed opens near 0. Queue: fold into the
next console card (Q-S1c-4) as part of the read-buffer boots. Expected: field transitions about -170 to -870 ms, battle
entry about -500 ms.

### Task 9: FFNx's dynamic vertex/index buffers without a GPU wait; glFinish off on Switch 1 [Switch 1]

Orphan (or ring-buffer x3) the dynamic vertex and index buffers FFNx updates every frame in bgfx's GL backend, so an
update never waits for the GPU (new bgfx patch); then ship `FF7_GL_NOFINISH=1` as Switch 1's default. Console A/B on
the Guard Scorpion save (analysis §4.4, "Q-S1c-6"): steady boss windows from about 18.7 ms toward 15 ms, buffer update
time back under 1 ms, render-thread CPU down. Switch 2 (Vulkan) untouched.

### Task 10: The battle swirl's textures kept between battles [shared]

The swirl at every battle start creates 4 textures (about 80 ms of a 141-209 ms stop). Keep them alive across battles
(created once). Expected: swirl stop about -80 ms from the second battle on.

### Task 11: Textures reloaded at every mode change kept (any mod) [shared]

With Echo-S, DDS textures are reloaded at every battle end and field return (80-117 ms). Keep already-decoded
replacement textures across mode changes in a bounded cache (generic: whatever mod supplies them), evicting by size.

Also noted, not yet tasks: the unexplained ~390 ms per battle entry (to be re-measured after Tasks 0-4), movie opens
(mk8 1.3 s once), and a one-off render `buf` stall (1.0-1.7 s at f136, no mods; analysis §4.4 "Q-S1c-7" re-runs the route
to catch it again).

---

## Addendum 2 (2026-12-20, after Q-S1c-5; `.superpowers/sdd/s1c/progress.md` "Q-S1c-5 RESULT part 1/2")

Q-S1c-5 on the heavy 6-mod set (about 11 GB of `.iro` archives): with the 2 GB default, Prepare filled the budget in
the profile's order (Avalanche, SYW Battle, part of Cosmos). Echo-S and SYW Spells got nothing, so the stops stayed
(Echo-S voice lines took 0.3-1.2 s each to extract at first use). With "Everything", all 43,013 files were prepared
(21 GB) and the stops fell sharply: field stop time 20.1 s → 5.8 s, none over 1 s, worst 2.4 s → 0.65 s; battle stop
time 10.3 s → 4.2 s. That run took 54 minutes (about 6.5 MB/s), one file at a time, with a `.part` file and a rename
per file.

**Decision (Zak, 2026-12-20): on Switch 1 the default is "Everything that fits".** "Everything" already stops with
`reserve_bytes` (1 GiB) left free; this addendum makes it the default and makes it fast and fair. The order is
**8, 12, 13**.

### Task 12: Prepare: fair order across mods, parallel workers, timed steps [shared code]

**Files:** `src/mods/mods.cpp`, `src/mods/mods.h`, `src/mods/iro.hpp/.cpp` (a reader each worker can use without
sharing a `FILE*`), `tests/mods/test_mods.cpp`, `tests/mods/make_test_mods.py`.

- **Order (replaces D6's cross-mod order; within a mod D6 stays: compressed first, then smallest stored first).** Merge the mods' lists into one queue. Each step takes the next entry from the mod with the fewest stored bytes queued so far (ties: profile order). The budget and the space stop apply along this merged queue. An entry that does not fit the budget is `over_budget`, and the walk goes on, so smaller entries that still fit are taken. Bump `kPrepareVersion` to 2, so every plan hash changes once.
- **Workers:** `FF7_PREPARE_THREADS` (default 3; 1 = one at a time as today; clamped to 1..4; one line when set).
  - The workers take entries from the merged queue. Each reads through its own archive handle: the shared `FILE*` of `IroArchive` is never used by two threads.
  - Unpacked bytes in flight are capped at 192 MB. A worker waits for room, but an entry always runs when nothing else is in flight.
  - All workers are joined before `ff7_mods_prepare` returns: no detached thread.
  - Only the launcher calls `ff7_mods_prepare`. Verify the game never does. If it does, it runs with 1 thread there (Global Constraints: no new game thread).
  - These keep their Task 6 meaning: cancel (no `.part` left), space stop, and progress (from one thread at a time, at most every 250 ms, with the final count always sent). A mod's `.ff7r-prepared` marker is written when all its picks are done, with none failed or cancelled.
  - Path-index notes and the cache-limit accounting (`cl.lock`) stay correct under concurrency.
- **Timers:** the summary line gains `, <n> thread(s), read <ms>, unpack <ms>, write <ms>, file ops <ms> (create + close + rename), <MB/s> MB/s written`. These are the steps' times summed across workers. One line per mod with work: `[mods] prepare: <archive>: <n> extracted, <MB> MB, <ms> ms`. With `FF7_PERF` off, the timers are steady-clock reads per entry, not per chunk.
- **Tests:**
  - `test_prepare_fair_share`: two fixture mods of very different sizes and a budget well below their sum. Both mods get entries, and the smaller mod's share is not starved.
  - `test_prepare_threads_identical`: `FF7_PREPARE_THREADS=1` and `=3` produce byte-identical cache trees, the same counts and the same markers.
  - `test_prepare_budget`, `_cancel`, `_space_stop`, `_wipes_stale_folder` and `_stored_streaming` pass with 3 threads.
  - Run `test_mods` once under `-fsanitize=thread` if the test script can (say so if not).
- **Check:** `bash tools/test_mods.sh`, `bash tools/test_launcher.sh`, nx_check fast, both game builds, the cache-key diff, the A57 scan.
- **Commit:** "nx: Prepare shares the budget fairly across mods, unpacks on worker threads, and times its steps".

### Task 13: Play defaults to Everything that fits on Switch 1, with time left [launcher]

**Files:** `src/launcher/core/console.hpp` (Switch 1 `prepare_mb_default` = `Play::kPrepareEverythingMb`; Switch 2
stays 0), `src/launcher/core/settings_rows.cpp`, `src/launcher/core/play.hpp/.cpp` (`prepare_text`),
`src/launcher/ui/app.cpp`, `tests/launcher/*`, `tests/launcher/test_console_traits.py`, `docs/NX_CONSOLE_QUEUE.md`.

- **The row:** the option "Everything" becomes "Everything that fits". The note becomes: "Unpacks mod files before the game starts so it doesn't stop to unpack them while you play. The first time, and after you change mods, this can take a while for large mods. It always leaves 1 GB of the SD card free."
- **The dialog:** after at least 10 s and 1% of bytes done, `prepare_text` appends ", about <N> min left" (or "less than a minute left"). The rate is stored bytes done over the elapsed time. The hint becomes: "This happens once, and again only when you change mods. Press B to skip: the game then unpacks the rest when it first needs them." The time estimate is pure (elapsed time is passed in) and unit-tested.
- **Tests:** `test_console_traits.py` expects Switch 1 Everything and Switch 2 0. Also test the `prepare_text` time-left cases and the row's label.
- **Queue Q-S1c-8 (Switch 1, handheld, heavy 6-mod set, `FF7_PERF=1`, about 20 min):**
  - Before each boot, Claude moves two mods' cache folders aside over FTP: one with many small files (Echo-S) and one of compressed DDS (Cosmos). Prepare then redoes them.
  - Boot 1: `FF7_PREPARE_THREADS=1`. Boot 2: the default.
  - Each boot is Play, wait for the dialog, then the title screen (no gameplay needed).
  - Read the MB/s and the step timers. Expected: boot 2 at least 2x faster if unpacking or file ops dominate. If the card's write speed dominates, the timers say so.
  - Afterwards, Claude restores env.txt and deletes the aside folders.
- **Commit:** "nx: Switch 1's Play prepares everything that fits by default, with the time left".

---

## Addendum 3 (2026-12-20, after Q-S1c-9): the battle clock [Switch 1, handheld]

Q-S1c-9 (heavy mods, all prepared, 7 battles, handheld) alternated battles between stock 307.2 MHz and 384 MHz
(`0x00020004`, 1020/384/1331.2). Frames over 25 ms: stock about 3.4% (1.95-4.92%), 384 MHz about 1.2% (1.10-1.43%).
The slow frames are not at battle start: there, one loading frame of 0.45-0.7 s is CPU and file work that no GPU clock
helps. They come in mid-battle bursts during big effects (up to 30-35 slow frames in 5 s; GPU about 23-29 ms real) and
on the victory screen. 384 MHz removes most of the bursts.

**Decision (Zak, 2026-12-20):**
- battles run at 384 MHz by default;
- they step up to 460.8 MHz (`0x92220008`, 1020/460.8/1331.2; the memory clock stays at the handheld default) only while frames run late, and drop back after a quiet spell;
- fields, menus and the world map stay at stock;
- docked play and Switch 2 are untouched.

### Task 14: Battle clock policy with a boost on late frames [Switch 1]

**Files:** `src/nx/nx_perf.h/.c` (pure, host-tested state: today's experiment lives here), `src/nx/nx_perf_sys.c`
(apm calls on the main thread; the existing hold/release and restore paths), `src/nx/nx_frames.*` (the per-frame
signals), `src/nx/nx_main.c` (setup), tests under `tests/nx/` (the existing pure perf tests), `docs/NX_NOTES.md`,
`docs/NX_CONSOLE_QUEUE.md`.

- **The policy works without `FF7_PERF`.** The battle detection (`nx_perf_battle_step`) and the apm machinery (`apm_apply`, `apm_hold`/`apm_release`, `nx_perf_apm_restore` on every exit path) exist today for the `FF7_PERF_APM_ALT` experiment. Factor what is needed so the policy runs in a normal game. `FF7_PERF` still adds its window lines.
- **The knob:** `FF7_BATTLE_CLOCK`. `0` = stock everywhere. `1` = 384 MHz in battles, with no boost. `2` (the default on Switch 1) = 384 MHz plus the boost. Anything else falls back to the default with one line. If `FF7_PERF_APM_ALT` is set, the experiment wins and the policy is off (one line). On Switch 2 and Mac the policy does nothing.
- **When battles enter and leave:**
  - On entering a battle: set 384 MHz.
  - On leaving it, and on every exit path: restore the configuration read at start-up (stock).
  - Handheld only. Docked sets nothing, as today's experiment does. A dock or undock mid-battle needs no action: apm applies the Normal-mode configuration only in handheld.
  - Battle 1 is detected the same way the experiment detects it today.
- **The boost (pure state machine, decided per frame on the game or frames thread; the apm call happens on the main thread, as today):**
  - A frame counts as **late** when its present interval (swap to swap) is over 17.5 ms **and** its game-thread work was under 16 ms. That rule leaves out CPU loads, such as the battle-entry load frame, which a clock cannot help.
  - Boost to 460.8 MHz when at least 3 late frames fall within the last 30 presented frames.
  - Drop back to 384 MHz after 5 s with no late frame.
  - At most one apm change per 500 ms (the hysteresis).
  - Leaving the battle always returns to stock.
  - Put the thresholds in one place as named constants.
- **Logs:**
  - one line at start-up with the policy and its configurations;
  - per battle, at its end: `nx: battle clock: battle <k>: 384 MHz, boosted <n> time(s), <s> s at 460.8 MHz`;
  - every failed apm call: one line with its rc, after which the policy goes to stock for the rest of the run (no retry storm).
  - Each change, when `FF7_PERF` is on.
- **Tests (pure):**
  - The entry load frame (work about 500 ms) does not boost.
  - 3 late GPU frames within 30 do boost.
  - 2 late frames do not.
  - 5 s quiet returns to 384 MHz.
  - Changes are rate-limited.
  - Leaving the battle restores stock.
  - Docked sets nothing.
  - Knob values 0, 1 and 2 and invalid ones behave as stated.
  - The experiment knob overrides the policy.
- **Check:** the exit-path guard test (`tests/nx/test_exit_path_guard.py` on the Switch 1 ELF): no IPC held across `__appExit`, no new `--wrap`, no code after atexit. Also nx_check fast, the Switch 1 game build plus the A57 scan, and the Switch 2 game link.
- **Queue Q-S1c-10** (Switch 1, handheld, heavy mods, `FF7_PERF=1`, about 20 min): 6 or more battles, including the heaviest-effect fight available (a boss; limits and summons if possible).
  - Expected: battle frames over 25 ms at or under about 1.2% (Q-S1c-9's 384 MHz) or better.
  - The battle-clock lines show boosts during big effects.
  - Fields read stock clocks in the sys lines.
  - Clean exits, and no change in crash_reports.
- **Commit:** "nx: Switch 1 battles run at 384 MHz, boosting to 460.8 MHz while frames run late (FF7_BATTLE_CLOCK)".

---

## Addendum 4 (2026-12-20, after Q-S1c-8 boot 1): keep the mod cache across updates; honest progress

Q-S1c-8 boot 1 on card v6 found the launcher's "Clear it after updates" (`cache_refresh.cpp`, upstream's
refreshCaches) emptying the whole mod cache on every new kit version (`launcher: kit updated: caches cleared (22.4
GB)`). It ran inside Play before the first progress report: 43k files deleted while the dialog showed only "Preparing
mods…", the launcher's clock froze, and the console's network services starved. Prepare then re-extracted everything
(21.7 GB, 58 min until Skip). The timers (one thread) put the cost on the card, not the CPU:
- write 45% (about 14 MB/s);
- create + close + rename 31% (about 25 ms per file);
- unpack 16%;
- read 7%.

**Decision (Zak, 2026-12-20):** app updates keep the unpacked mod files. A future update that changes how files are
unpacked builds in its own check.

### Task 15: Keep the mod cache across updates; progress by bytes with a real time-left; no silent phases [shared launcher + mods]

**Files:** `src/launcher/core/cache_refresh.cpp/.hpp`, `src/launcher/core/play.hpp/.cpp`, `src/launcher/ui/app.cpp`,
`src/mods/mods.h`, `src/mods/mods.cpp`, `tests/launcher/*`, `tests/mods/test_mods.cpp`, `docs/NX_NOTES.md`,
`docs/NX_CONSOLE_QUEUE.md`.

1. **Updates keep `modcache/`.**
   - On a new kit version, `refresh` clears only `cache/modfiles/` and `cache/sfx/`. It logs `launcher: kit updated: menu caches cleared (<size>); the mod cache is kept (each mod's folder is stamped)`, where the size covers only what was cleared.
   - A constant `kModCacheFormat` (1) is stored in the settings as `modcache_format`. When it differs, the whole mod cache is cleared once, with its own line. This is the hook for a future update that changes unpacking.
   - Per-mod clearing when a mod changes (`modcache.stamps`) stays as it is.
   - Tests:
     - a kit update keeps a modcache file and clears the sfx/modfiles files;
     - a `modcache_format` change clears modcache;
     - a changed mod still clears only its own folder.
2. **No silent phase in Play.**
   - Every slow step before unpacking shows text in the dialog: clearing a changed mod's folder ("Removing old files of <mod>…"), and Prepare's plan phase ("Checking mods: <n> of <m>").
   - The launcher's screen must keep updating during all of Play: the clock ticks and the dialog redraws. Find what blocked the UI thread during the 22 GB delete (a lock the frame loop takes, log writes on the UI thread, or something else). Fix it, or explain why it cannot recur.
3. **Progress by bytes, and a time-left that is right.**
   - `ff7_mods_prepare_progress` gains the stored bytes still to extract after the plan (present files excluded) and the stored bytes extracted so far, plus a phase (checking or unpacking).
   - The dialog's first line during unpacking becomes "Unpacking mods: <x> of <y> GB (<n> files)". Here y counts only what needs unpacking, followed by the time left.
   - The time left is the to-extract bytes remaining divided by the rate over the last 30 s of extraction. It is shown from 10 s of extraction and 1% done. Implement it as a pure, unit-tested function (with an injectable clock and samples) covering:
     - a long checking phase does not inflate it;
     - files already present do not count;
     - a steady rate gives a steady estimate.
4. **The dialog's text wraps** inside the dialog: the hint line was cut off on the console.
5. **The file-op cost, split and A/B-able.**
   - Split the summary's "file ops" into `create <ms>, close <ms>, rename <ms>, mkdir <ms>`.
   - Add `FF7_PREPARE_RENAME` (default 1: write `.part`, then rename, as today). 0 writes straight to the final name, for measurement only. With 0, a cancel still removes the file being written. NX_NOTES must say that a power loss mid-write can leave a truncated file, which is why 1 stays the default.
   - Each knob logs one line.
6. **Queue:** rewrite Q-S1c-8 for the card as it now stands (mod cache full).
   - Before each boot, Claude moves aside the Avalanche Arisen and SYW Battle folders, and one Echo-S voice folder for the many-small-files case. Choose the folder from the cache listing the implementer can infer, or say "a VO subfolder Claude picks".
   - Four short boots:
     1. threads 1, rename 1;
     2. threads 3, rename 1;
     3. threads 3, rename 0;
     4. threads 1, rename 0.
   - Each boot is Play, wait for the title, quit.
   - Then a Play with nothing changed: the fast path, the dialog gone in about 1 s.
   - Q-S1c-10 (battles) follows on the same card.

**Check:** test_mods, test_launcher, nx_check fast, the Switch 1 game build plus the A57 scan and the exit-path guard,
the Switch 2 link, and the cache-key diff.
**Commit:** "nx: app updates keep the mod cache; Play shows every slow step, progress by bytes with a windowed time left".

---

## Addendum 5 (2026-12-21, after Q-S1c-8 boot 0 on card v7): Prepare must never starve the console

Q-S1c-8 boot 0 ran Task 15's build with Prepare's default of 3 threads. The paced Echo-S delete was fine: 23,209
entries in 288.6 s, with the clock ticking the whole time. The moment unpacking began, the whole console stalled:
- the launcher's clock froze;
- HOME did nothing;
- ping and sys-ftpd went dead for over 15 minutes, until a forced power-off.

The files on the card show extraction kept going through the stall: small files at minute 2, then movie files at
minutes 6-10. So it was not a deadlock. Three workers kept the console's file-system service, which the system's own
services share, busy without a break; libnx opens 3 fsp-srv sessions. One thread never did this in a 58-minute run.
See `.superpowers` hang investigation H1 (local).

One thread already keeps the card about 84% busy, so extra threads can only speed up decompression, about 16% of the
time.

### Task 16: Prepare yields to the console (one thread by default, background file priority, paced); the Play dialog's text wraps [mods + launcher]

**Files:** `src/mods/mods.cpp`, `src/mods/mods.h` (keep its CRLF line endings: restore them if Task 15 converted the
file), `tests/mods/test_mods.cpp`, `src/launcher/ui/app.cpp`, `src/launcher/ui/mods_tab.cpp` (the trim dialog),
`src/launcher/ui/ui_util.hpp`, `docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`.

1. **One thread by default.**
   - `kPrepareThreadsDefault` becomes 1 on every console.
   - `FF7_PREPARE_THREADS` stays a 1..4 knob.
   - NX_NOTES records why, with the boot-0 evidence: the stall, the card's file times showing it kept writing, and the 84% / 16% split.
2. **Background file priority.**
   - On `__SWITCH__`, every thread that extracts (worker 0, the caller, included) calls `fsSetPriority(FsPriority_Background)` before its first file operation.
   - The caller restores the priority it had before returning. Check in libnx's source/headers whether the call is per-thread (TLS) or per-session, and say which in a comment.
   - One log line per run: `[mods] prepare: file priority: background`, or the failure if the API has no effect.
3. **Pool-wide pacing of extraction.**
   - A gate shared by all workers bounds the share of wall time with any file operation in flight: open, read, write, close, rename, mkdir, stat.
   - The default is the same duty cycle as RemovePace: after 20 ms of combined file work, every worker waits until 5 ms have passed with none in flight. Reuse RemovePace's constants: one definition, not two.
   - `FF7_PREPARE_PACE`: 1 (default) or 0, measurement only. Logged once per run with the time paused in the summary: `, paused <ms>`.
   - Unit-test with an injectable clock: the gate's duty cycle holds, and no worker starves or deadlocks under cancel or stop.
4. **The Play dialog's lines wrap inside the dialog** (Task 15's `content->setWidth(DIALOG_WIDTH)` at app.cpp:353 did not: still cut off on the console).
   - Find in borealis' source (the launcher's borealis tree or patch) why: Label measuring, the dialog's container, or text set after layout.
   - Fix it the way `text_dialog`/`dialog_content` (ui_util.hpp:142-200) already wrap on the console. Those labels are given a width by their box; set left, with the launcher's side padding.
   - Apply the same fix to the trim progress dialog (Task 15 minor M9).
   - If borealis needs a fixed label width (`setWidth` on each label) or a re-layout after `setText` (`invalidate`), say which.
5. **Queue Q-S1c-8 rewritten for what remains.** Boot 0b, one thread, re-unpacks Echo-S; the tester is running it now on card v7. After it, the remaining boots are:
   1. threads 1 against threads 3, both with priority and pacing on;
   2. pacing 0 against pacing 1, at 1 thread;
   3. rename 1 against rename 0, at 1 thread.

   During every unpacking boot, Claude pings the console from the PC once a second and logs it (a Claude step). The tester watches the clock and powers off if it stays frozen for 2 minutes. The pass criteria require the clock and ping to stay alive throughout, and record the extraction cost of the pacing and the priority. Multi-thread becomes a default again only if 3 threads with priority and pacing keep the console responsive and beat 1 thread by over 10%.

**Check:** test_mods, plus its TSan copy; test_launcher; nx_check fast; the Switch 1 build, A57 scan and exit guard; the
Switch 2 link; the cache-key diff.
**Commit:** "nx: Prepare yields to the console: one thread by default, background file priority, paced; the Play dialog
wraps".

## Addendum 6 (2026-12-21, after Q-S1c-8c): a shorter "Checking mods"; Prepare's lines survive a restart

Q-S1c-8c passed and kept Task 16's defaults (NX_NOTES "Prepare yields to the console"). Prepare's plan, "Checking
mods" in the dialog, took 39-40 s in every boot that was not the fast path, even though only 3 of the 6 mods had
changed. It reads the LZMA heads of every archive entry of every mod, 16,474 heads in 10,314 reads, because the fair
budget walk needs every entry's unpacked size. Those sizes depend only on the archive file, which the mod's cache stamp
already identifies (`stamp_line(m)`). Remembering them per mod turns a re-plan with one changed mod into reading only
that mod's heads.

Also, boot 5's Prepare detail lines were lost. launcher.log keeps two starts, and Quit to launcher plus the next app
start rotated it out.

### Task 17: Prepare remembers each archive's unpacked sizes; the launcher keeps four logs [mods + launcher]

**Files:** `src/mods/mods.cpp`, `src/mods/iro.cpp` (if `lzma_sizes` changes), `tests/mods/test_mods.cpp`,
`src/launcher/nx_launcher_brls.cpp`, `docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`. Keep each file's line endings
(mods.h is CRLF).

1. **A sizes file per mod cache folder, `.ff7r-sizes`.**
   - What it holds: for each LZMA entry of the archive, its unpacked size, keyed so a lookup is exact. The key is the entry's offset in the archive, or its index if indices are stable for one stamp.
   - Its header carries:
     - a format version;
     - the hash of the folder's stamp line, so it is valid only for the archive copy that made it;
     - the entry count;
     - a checksum of the body.
   - It is written only when the plan read every head of that mod successfully. A head that could not be read (`-1`) is never cached, so it is tried again next run.
   - It is written atomically (`.part`, then rename, as the extraction does), inside the paced gate, at background priority (the plan's thread already has it).
   - It is read only when the folder's stamp matches (`m.cache_trusted`, or the same check the plan makes).
   - On any mismatch (version, stamp hash, count, checksum, a missing key, a short file), the plan reads the heads as today and says so in one line per mod, naming the reason, then rewrites the file. Never silent, never trusted on partial data.
   - It is a cache marker like `.ff7r-stamp` and `.ff7r-prepared`. `is_cache_marker()` must include it, so no listing, eviction, prune, budget count or file count treats it as an extracted file. Check every caller of `is_cache_marker` and every place that names the two existing markers.
   - Wiping the folder (a changed stamp) removes it with everything else.
2. **The plan line splits its time:**
   `[mods] prepare: plan <ms> ms (<n> compressed size(s): <c> from .ff7r-sizes, <r> read in <k> read(s) taking <ms> ms, <f> folder(s) listed taking <ms> ms), paused <ms> ms`.
   - Keep the existing numbers' meaning.
   - Update every test that matches this line.
3. **Tests:**
   - The second plan of an unchanged archive reads 0 heads, and its plan, picks and hash are equal to the first's.
   - A changed stamp, or a corrupt, short, wrong-version or wrong-count sizes file, falls back to reading the heads, logs the reason and rewrites the file.
   - An unreadable head is not cached.
   - The sizes file never counts as an extracted file anywhere: present count, budget, eviction, prune.
   - TSan copy clean.
4. **The launcher keeps four logs:** `launcher.log`, `launcher.prev.log`, `launcher.prev2.log`, `launcher.prev3.log`. Rotate oldest first, using the unlink-then-rename pattern already at nx_launcher_brls.cpp:194-199, because Horizon's rename does not overwrite. Update the comment there and NX_NOTES' log list.
5. **Queue:** add Q-S1c-11, a short check on the next card:
   - set two mods aside (the stage8c pattern), Play, and read the plan line: the unchanged mods' sizes come from `.ff7r-sizes`, and "Checking mods" is far below 40 s;
   - then the fast path.

   Add it to the same session as Q-S1c-10, before the battles. Claude stages it; the tester only presses Play.

**Check:** test_mods, plus its TSan copy; test_launcher; nx_check fast; the Switch 1 build, A57 scan and exit guard; the
Switch 2 link; the cache-key diff.
**Commit:** "nx: Prepare remembers each archive's unpacked sizes (a shorter Checking mods); the launcher keeps four logs".

## Addendum 7 (2026-12-21, after the entry-stop analysis): the battle start's generated files stay in memory

A read-only analysis of Q-S1c-9's logs (`.superpowers/sdd/s1c/analysis-entry-stops.md`, local) split the warm battle
entry, about 676 ms over three frames (~478 + ~75 + ~123 ms), with all mods prepared.

At every battle's 3D-data init, game code at 0x670DA4 (FFNx's `create_dx_sfx_something`, `ff7_data.h:185`; also once
at boot) rebuilds the 16 polygon-type files `TF2D.P` ... `SGT3D.P`:
- each is opened with FF7 mode CREATE (FFNx `open_file` → `fopen(.., "w+b")`, `ff7/file.cpp:499`), written about 10
  times, and closed;
- each is then opened again by `load_p_file` (`loaders.cpp:221`) and read back;
- each open is stat'ed first, because `attempt_redirection` (`redirect.cpp:42`) calls `fileExists` when
  `wantsSteamPath` is set (this port is detected as the 2026 rerelease).

That makes 32 opens, 32 stats and 16 write-and-close cycles on the SD card per battle: ~160 ms measured in fopen and
stat, plus an estimated 30-100 ms of untimed writes and closes, or 40-55% of frame 1.

Separately, FFNx's fourth direct-mode path form (`file.cpp:273`, `lgp_current_dir` empty) builds `direct/char//X`. The
path index rejects the empty component (`name_ok`, `src/hle/ff7_path_index.c:138` via `resolve` :411) and answers
UNKNOWN, so each such probe is a real failed open on the card: 54 of 55 failed opens in Q-S1c-9. That costs 30-40 ms
per field return, 30-115 ms per field entry, 5-8 ms per battle exit, and 3-6 ms per battle entry.

### Task 18: The game's generated .P files served from memory; `//` probes answered by the path index; write/close timed [FFNx patch + hle + perf]

**Files:**
- `patches/ffnx/nx-0025-generated-p-files-in-memory.patch`, made with the same export procedure as nx-0022..0024 and
  checked with `cmp`;
- `src/hle/ff7_path_index.c`, `src/nx/nx_perf.c`, `src/nx/nx_perf.h`;
- their tests (`tests/` next to the existing path-index and perf tests);
- `docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`.

1. **Generated `.P` files in memory (FFNx, all consoles).**
   - In `open_file`/`close_file` (`ff7/file.cpp`), a non-LGP open in CREATE mode of a name that `attempt_redirection`
     treats as a cache file (`isCacheFile`: the `.p` rule), with no mod redirect for that name, gets a memory-backed
     `FILE*` (newlib `fmemopen`/`funopen`, or a small growable buffer behind `funopen`; pick whichever newlib on
     devkitA64 and the host test toolchain both have, and say which). Nothing reaches the card.
   - On close, the bytes are kept in a process-lifetime table keyed by the normalised name, replacing any earlier
     copy. Nodes are allocated with malloc and never freed, and the table's lock is a constant-initialised mutex (exit-path rules).
   - A later READ-mode open of the same name with no mod redirect reads from that copy. If there is no copy (never
     created this run), it falls through to the card as today.
   - With a mod redirect for that name, the card or the mod path is used exactly as today. That is the generic rule:
     no file names hard-coded beyond FFNx's own `.p` cache-file test.
   - Skip the `fileExists` stat in `attempt_redirection` (`redirect.cpp:42`) for cache files whose result cannot
     change the outcome (lever 1a). Check the code that follows to confirm the outcome is the same, and say so in a
     comment.
   - Knob `FF7_PFILES_RAM` (default 1; 0 = today's card path, for the console A/B), with one line per run naming the
     state.
   - Counters in the perf `hitch files` line: `pmem <creates>/<reads>`.
   - Memory: log the table's total bytes once, after the first battle's regeneration (expected: tens of KB).
2. **`//` paths answered by the path index.** `resolve` (and `ff7_pathindex_lookup`'s `name_ok` check, :575) collapse
   empty components the way `normalise` (:159) already does for notes, so `direct/char//AACD.P` is looked up as
   `direct/char/AACD.P`. Keep `..` and other invalid names refused, and keep the mod overlay and mapping order as is.
   - Test: an absent `a//b` answers ABSENT once the index knows `a/`, and a present `a//b` answers PRESENT (resolving to
     the single-slash host path).
3. **Write, close and seek timed (perf).** Add the file-call kinds `write n/ms` and `close n/ms` (FFNx `write_file`
   and `close_file`, plus the HLE WriteFile and CloseHandle if they pass through the same counters), and `seek n`
   (count only), to the `hitch files` line and its documentation (`nx_perf.h` ~367).
   - Also add one span around the call at `graphics_render_sub_68A638 + 0xD3` → 0x670DA4 (FFNx `replace_call_function`
     to a timing shim; the shim lives in the patch), reported as `pgen n/ms`.
   - Update every test and parser that reads the `hitch files` line (grep `tools/nx/perf_report*` and the tests).
4. **Queue Q-S1c-12** (on the next card, in the same session as Q-S1c-10 if the card is ready before it starts, else
   the next session): one boot, 4 or more battles handheld, the heavy six-mod set:
   - first half `FF7_PFILES_RAM=0`, a relaunch, then the second half at the default;
   - read battle-entry frames 1-3 (frame ms, fopen and stat counts, `pmem`, `pgen`, `write`, `close`, unattributed);
   - FTP-list the game root before and after the default half: the 16 `.P` modification times must not change during
     the default half;
   - field entries and returns: `fopen (fail N)` near 0 where Q-S1c-9 had 53.
   - Each step says what the screen shows and when HOME is safe, and carries: "Do not touch prod.keys, title.keys or
     other key files on the card."

**Check:** test_mods and its TSan copy, the path-index tests, the perf tests, nx_check fast, the Switch 1 build with
its A57 scan and exit guard, the Switch 2 link, the cache-key diff (the FFNx patch must not touch any cache-key input).
**Commit:** "nx: the battle's generated .P files stay in memory; // probes answered by the path index; write/close
timed".

## Addendum 8 (2026-12-21): FFNx's external world mesh on Switch 1

Read-only analysis: `.superpowers/sdd/s1c/analysis-worldmap-gaia.md` (local). A mod that uses FFNx's external world map
mesh (`enable_worldmap_external_mesh`) submits each glTF shape on its own: the one published world mesh has 2,187 shapes
at the start of the game, and FFNx's distance and side test keeps about 3,350 copies of them a frame (the world is drawn
as a 3x3 grid). With lighting each is drawn into the shadow map and then lit: about 6,700 draws a frame, where our logs
show 77-182 in battles. Estimated 33-134 ms of render thread a frame on Switch 1. The work is generic: it is FFNx's
drawing of any external world mesh, and nothing here may name or detect a mod.

### Task 19: External world mesh: skip what cannot be seen, upload once, count it; the world map in the headless run [FFNx patch + test]

**Files:** `patches/ffnx/nx-0026-*.patch` (or the next free number; the export procedure of nx-0022..0025),
`src/nx/nx_perf.{c,h}` and `src/host/ff7_perf.c` for the counters, `src/ffnx_port/test_m3.cpp`,
`tools/run_headless_mac.sh`, their tests, `docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`.

1. **The world map in the Mac headless run.** One script row (wait for the world map mode, walk, exit) and one runner
   case with `FF7_QUICKBOOT=continue`, taking the save and an optional mod profile from the environment (no save, mod
   or path in the repo; skipped with one line when not given). Run it without a mod first, then with a mod that has an
   external world mesh. Report: does the save start on the world map, does it survive walking, is anything `runs
   interpreted`, the submits per frame before and after this task.
2. **Shadow pass:** in `drawWorldMapExternalMesh`, skip `drawToShadowMap` for a copy whose bounds cannot touch the
   light's box. Same picture: only what the box would clip.
3. **View test:** a real test of the copy's bounds against the camera's view, in place of today's distance and side
   test, for the lit or plain pass. The vertex shaders bend the world (FFNx's spherical world transformation), in both
   passes: the bounds tested must cover the bent shape, or carry a margin that provably does. Say how it was shown. When
   in doubt keep the copy.
4. **Upload once per load:** `updateExternalMeshBuffers` after the last file of a load, not after each.
5. **An undrawn (catch-up) frame** returns early, after the texture animation step.
6. **Knob `FF7_WORLDMESH_CULL`** (1 by default, 0 = FFNx's own tests), with one line per run: the console A/B, and the
   way back if something goes missing at the edge of the screen.
7. **Counters (FF7_PERF):** in the world map windows, `wmesh kept <n> shadow <n> of <shapes x 9>`, and one line per load:
   shapes, vertices, textures, ms (parse, textures, upload).
8. **Tests:** the two bounds tests as pure functions: inside, outside, touching each plane, a huge shape around the
   camera, a shape behind it that bends into view, the 3x3 grid's offsets.

**Check:** the new headless runs, nx pure and perf_report tests, nx_check fast, the Switch 1 game build with its A57 scan
and exit guard, the Switch 2 link, the cache-key diff, the patch series on a fresh FFNx clone.
**Commit:** "nx: external world meshes draw only what the camera and the light can see; loaded once; the world map in the
headless run".

### Task 20: External world mesh: shapes merged by texture [FFNx patch]

**Dropped 2026-12-22:** replaced by Tasks 29 and 30 (addendum 13).

After Task 19, in a patch of its own. At load, opaque shapes with the same texture, the same animation and the same draw
state that lie in the same map block (block size chosen from the counts, said in the report) become one index range, so
one draw. Blended shapes keep their order and stay single. Bounds per merged range; Task 19's tests work on them. Knob
`FF7_WORLDMESH_MERGE` (1 by default, 0 off, one line). Aim: under 600 draws a frame, both passes, in the headless run's
count. Test: the merged index list holds exactly the source triangles, once each. Same checks as Task 19.

### Console: Q-S1c-13, the world map (replaces Q-S1c-3)

Boots: (1) no external mesh; (2) the mesh mod alone, defaults; (3) the same with `enable_lighting` false through
`ffnx_extra`; (4) only if the picture has holes: `FF7_WORLDMESH_CULL=0`. Then, as a separate run, the tester's own full
mod set. Each boot: walk 2 minutes, one full camera turn, one battle and back, one town and back.

## Addendum 9 (2026-12-21): CPU boost during loading stops [Switch 1]

After Task 18 the largest part of a loading stop is CPU work on the game thread: in the warm battle entry ~233 + ~55 +
~107 ms of the three frames is unattributed time (`.superpowers/sdd/s1c/analysis-entry-stops.md`, local, lever 2), and a
field entry has 70-170 ms of it. Horizon has a mode for this: `appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad)` runs the
CPU at 1785 MHz instead of 1020 and drops the GPU to its minimum (76.8 MHz). Expected: ~120-200 ms off a battle entry.
It is unproven here, so it ships off, with an A/B mode for the console.

### Task 21: CPU boost while a frame is stalled on loading [Switch 1; nx only, no FFNx patch]

**Files:** `src/nx/nx_perf.h` (the pure policy and state machine, as `nx_bclk` is), `src/nx/nx_perf_sys.{c,h}`,
`src/nx/nx_frames.c`/`nx_main.c` where the pump and the setups are called, `tests/nx/test_nx_perf.c`,
`tests/nx/test_service_balance_guard.py` if it needs the new call, `tools/nx/perf_report.py` and its test,
`docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`.

1. **The rule is generic: a stalled frame, not a list of screens.** The game thread publishes the tick of its last drawn
   frame (one atomic word). The main thread's pump turns the boost on when the frame in progress has lasted
   `NX_BOOST_ON_MS` (40 ms) or more. It turns it off when the game thread has drawn `NX_BOOST_OFF_FRAMES` (2) frames in a
   row with intervals under 25 ms, or after `NX_BOOST_MAX_MS` (3000 ms) in a row; after the cap it does not turn on
   again until a frame under 25 ms was drawn. The battle entry's three frames are then one boosted stretch.
   - Not before the first drawn frame, not while a movie plays, not with the quick menu or the focus park holding the
     game, not once a teardown or an exit has begun. Find how each of these is already known to the pump; say in the
     report which signal is used. A state that cannot be told apart from a load is bounded by the cap.
   - Check the pump's real period (the comments say 10 ms and 100 ms in different places). If it can be over 20 ms while
     a frame is stalled, say so and what it costs; do not add a thread.
2. **Knob `FF7_LOAD_BOOST`** (independent of `FF7_PERF`): `0` off (the default for now), `1` every stall, `alt` every
   second stall (the 2nd, 4th, ...), for a one-boot A/B. Anything else: the default, with one line. One line at start
   says what was decided. Switch 2 logs that it is ignored when set.
3. **It must live with the battle clock.** The two calls are different (the applet's boost mode; apm's configuration for
   the Normal performance mode), and we do not know what a `FF7_BATTLE_CLOCK` set does while the boost is on, or what the
   boost's end restores.
   - The pump makes both, on the main thread, in a fixed order: while the boost is on, battle-clock changes wait; when it
     ends, the boost is turned off first, then the battle clock's wanted configuration is set again.
   - The battle clock must not judge frames drawn during a boost as late (the GPU is at its minimum by our choice): those
     frames are not judged, and the 60-frame entry grace is unchanged.
   - With `FF7_PERF=1`, log apm's read-back and the clocks after each on and off, for the first 6 stalls of a run only
     (reading clocks costs IPC): enough to see on the console what really happens.
   - A failed call turns the boost off for the rest of the run, with one line, and leaves the battle clock running.
4. **Exit paths:** `nx_perf_apm_restore` puts the boost mode back to Normal before it puts the stock configuration back,
   on every path that calls it today; nothing is added after the atexit handlers, no new session is held. A boost still
   on when the game faults: say what Horizon does, or that it is not known.
5. **Measurement:** each hitch line gains `boost on|off <ms>` (how much of the frame was boosted), so `alt` can be split.
   `perf_report.py` prints the hitch frames per mode, boosted against not: count, median ms, median unattributed, and
   the next 5 frames' worst interval (the price of the slow GPU). At the end of a run one line: stalls, boosted stalls,
   seconds boosted.
6. **Tests:** the pure state machine: on at 40 ms; one stretch across the 478/75/123 ms shape; off after 2 good frames;
   the cap and the re-arm; `alt`; exit while boosted; the battle clock's change deferred and then applied; a failed call;
   frames under a boost not judged late.
7. **Queue Q-S1c-14:** same card and session, after Q-S1c-12: one boot, `FF7_PERF=1`, `FF7_LOAD_BOOST=alt`, the heavy
   six-mod set, handheld: 6 or more battles and 4 or more field changes. Pass: boosted battle entries are at least 80 ms
   shorter (median) and the 5 frames after them are no worse; then the default becomes 1. Carries the usual screen, HOME
   and dock notes and: "Do not touch prod.keys, title.keys or other key files on the card."

**Correction to item 1 (2026-12-21, after the first implementation; it replaces item 1's on and off rules and the matching
tests of item 6):** both rules measured the whole frame, and a boosted frame is slow because of the boost. A battle frame
needs about 13 ms of the GPU at 307 MHz (Q-S1c-9: 7-9 ms reported, about 1.6 times that in real time), so about 50 ms at
76.8 MHz: no frame is under 25 ms until the 3 s cap, and every battle would start with up to 3 s at about 20 FPS. The on
rule would also take a GPU-late frame in a big effect for a load.

- Both rules look at the game thread's own work in a frame: its time outside `bgfx.frame` and outside the limiter's wait
  (the hitch line's `work`). The signal must exist without `FF7_PERF`.
- **On:** the frame in progress has `NX_BOOST_ON_MS` (40 ms) or more of own work so far, and the game thread is not inside
  `bgfx.frame` or the limiter now.
- **Off:** at the first drawn frame whose own work is under `NX_BOOST_GOOD_MS` (25 ms), so `NX_BOOST_OFF_FRAMES` is 1; or at
  the cap (3 s), which re-arms on such a frame, as before. A steady 30 FPS then ends a stall like 60 does.
- **Tests:** a GPU-late frame (own work 8 ms, 60 ms in `bgfx.frame`) never starts a boost; frames of 8 ms own work and 50 ms
  in all end one at the first; the 478/75/123 shape stays one stretch; a steady 30 FPS (limiter) ends it and re-arms.
- **Q-S1c-14** also reads: the boosted time beyond the last stalled frame (one frame at most), and the intervals of the 5
  frames after.

**Check:** nx pure tests, perf_report tests, nx_check fast, the Switch 1 game build with its A57 scan and exit guard,
the Switch 2 link, the cache-key diff.
**Commit:** "nx: CPU boost while a frame is stalled on loading (FF7_LOAD_BOOST, off by default)".

## Addendum 10 (2026-12-21): the world map at 60 FPS [Switch 1; runtime, every console]

Q-S1c-13's first boot measured the stock world map on Switch 1: 25-27.7 ms of game-thread work a frame in the open, the
GPU at about 9.5 ms, 36-45 FPS, the game at 62-78% speed. 82-88% of the work is one game function, 0x751EFC, which
transforms the terrain on the CPU in x87 code; the lift runs it at about 10 host instructions per x86 instruction
(`.superpowers/sdd/s1c/analysis-worldmap-cpu.md`, local). With an external world mesh and lighting off the game thread
needs 20-33 ms, so it is the limit there too.

### Task 22: Native world map terrain [nx; no lift or compile key]

**Files:** a new `src/host/ff7_world_native.{c,h}` (or beside the other overrides: follow the existing pattern), its
install where the other overrides are installed, a pure test under `tests/`, `tools/run_headless_mac.sh` if the comparison
needs a switch, `docs/NX_NOTES.md`, `docs/NX_CONSOLE_QUEUE.md`.

1. **Native versions, bit-exact:** 0x75F0AD (transform and bend a block's vertices) and 0x75F263 (transform again, project,
   on-screen flags); a native reject loop in front of 0x75F68C that calls the lifted function for each surviving triangle;
   0x68DAE1 and 0x66CFE8 where 0x75F68C reaches them often enough to pay for the override lookup. Same results in every
   byte the game can read afterwards: arrays, matrices, and any register, flag or x87 state a caller reads.
2. **Patched code:** each native function checks, once per install and again whenever the code may have changed, that the
   guest bytes it replaces are ones it knows; otherwise the lifted function runs, with one line saying so. Known variants:
   the game's own; FFNx's widescreen operands (0x75F271, 0x75F283, 0x75F289: read them, do not assume them); FFNx's
   external world mesh option (0x75F1A7, 0x75F234, 0x75F252). A mod's hext on these ranges falls back.
3. **With an external world mesh on:** find out what of 0x751EFC's output is still used (the mesh draws the ground). Give
   that variant the same native speed. If part of the work is proven to have no reader, skip it; if there is doubt, keep it.
4. **Fall back** to the lifted function also where the analysis says the native one does not cover it (0x75F68C with
   0xE36110 not 0; 0x75F0AD with a negative second argument).
5. **Knob `FF7_WORLD_NATIVE`** (1 by default, 0 = lifted, one line per run), and a check mode for the Mac run that runs
   both and compares, off by default and with no cost when off.
6. **All maps:** the overworld, the underwater map and the snow map use the same functions; the comparison covers what the
   headless run can reach, and random inputs cover the rest (block positions, camera heights, heights of vehicles).
7. **Counters (FF7_PERF):** in world map windows, the ms spent in 0x751EFC and the blocks processed.

**Tests:** native against lifted on random and recorded inputs, every output byte; the byte check's variants and the
fallback; the knob. **Check:** the headless world map (no mod; external mesh; lighting off; knob 0) with instruction counts
before and after, nx pure tests, nx_check fast, the Switch 1 game build with its A57 scan and exit guard, the Switch 2
link, the cache-key diff.
**Aim:** at most 12 ms of game-thread work on the console in the open map, with and without an external mesh.
**Queue Q-S1c-15:** the stock map and the mesh mod with lighting off, the same walk as Q-S1c-13, the knob at 1; one more boot
at 0 only if something looks wrong. "Do not touch prod.keys, title.keys or other key files on the card."
**Commit:** "nx: the world map's terrain transform runs natively".

## Addendum 11 (2026-12-22): dynamic lighting on Switch 1 [FFNx patches]

The goal: any mod that turns FFNx's advanced lighting on works on Switch 1 by itself. Simpler looks are fine; asking the
player for settings, or to leave a mod out, is not. Measured on the console with an external world mesh (real ms a frame at
the usual map camera): lit 62.6, of which the 4096 shadow map about 21, lit pixels about 35, the rest about 6; unlit 9.3.
Battles at 460.8 MHz: 42-52 lit, 8 unlit (384 MHz). A prototype of a lean lit program looks the same as today's in still
pictures of the map (`.superpowers/sdd/s1c/proto-lighting.md`, local).

### Task 23: Models keep the game's own light on the world map when advanced lighting is off [FFNx patch]

`Renderer::setGameLightData` drops the game's light data on the world map whenever an external mesh is on, also when
`enable_lighting` is off: the player's model is then drawn flat. Drop it only when `enable_lighting` is on. Reset the light
data before the external terrain, clouds, meteor and snake draws, so a model's lights do not tint them. Check the light's
direction against the stock map (the external mesh path has its own view matrix). His missing round shadow stays out of scope.
**Commit:** "nx: models keep the game's lighting on the world map with an external mesh and advanced lighting off".

### Task 24: A lean lit program, and shadows sized for the console [FFNx patch, shaders, Switch 1 defaults]

1. **The lean program:** the prototype's variant B (same formula; uniforms turned into linear light on the CPU; one bounds
   test; a 3x3 shadow filter in 4 reads) for smooth, flat and skinned models, and its field shadow counterpart. FFNx's full
   programs stay, and are used per draw for what the lean one does not cover: normal, PBR and IBL maps, framebuffer
   textures, debug output, the facial path, and whenever a mod supplies its own lighting shader. One line per run says
   which is in use, one line per reason the first time a draw falls back.
2. **Shadows on Switch 1 by default:** a 1024 map with 16-bit depth, a light box of +-12,000 units centred 2,500 ahead of
   the player on the world map and growing to 20,000 at flat camera angles, moved in whole texels with world-fixed axes, a
   bias of 40 units plus a 1.5-texel offset along the normal. Never the 1024 map alone: with FFNx's box and shader it
   self-shadows over the ground. In battles and fields: FFNx's boxes, with bias and offset checked there. The player's own
   "Shadow detail" choice wins over the default. Task 19's light culling follows the new box.
3. **Other consoles:** Switch 2 and the Mac keep today's look and defaults; the lean program may be used there only when
   its picture is proven the same, otherwise it stays Switch 1 only. Say which.
4. **Knob `FF7_LIGHT_LEAN`:** 1 (Switch 1's default), 0 (FFNx's programs and shadow map), `alt` (test builds: both sets
   exist, the picture switches every 10 s of play, and a small label on the screen names the one in use), one line per run.
5. **Pictures in motion:** besides the map, a battle model and a field model on a walkmesh, with a turning camera and moving
   limbs: shimmer, popping shadows, light leaking onto thin limbs, self-shadowing. Numbers per scene, and labelled pictures.
   If battles or fields show a difference, they may use more filter taps or their own bias: the budget is per mode.
6. **Counters (FF7_PERF):** in each mode's window, the draws through the lean and the full program.
7. **Tests:** the CPU-side uniform values and the light box (snapping, growth, bounds against the view) as pure functions;
   the choice of program per draw; the knob. The shader text checks of `tests/`' world cull test follow the new files.

**Check (both tasks):** the headless world map (mesh mod lit, unlit, knob 0) and field runs, nx pure tests, nx_check fast,
the Switch 1 game build with its A57 scan and exit guard, the GLES shaders in the kit, the Switch 2 link, the cache-key
diff, the patch series on a fresh FFNx clone.
**Aim:** 9 or less in the `gpu` column at the usual map camera (307 MHz) and in battles (460.8 MHz).
**Queue Q-S1c-16:** the mesh mod with lighting on: `alt` on the map (walking, turning), in one battle and in one town;
then the default alone for the times. "Do not touch prod.keys, title.keys or other key files on the card."
**Commit:** "nx: a lean lit program and console-sized shadows on Switch 1".

### Later tasks of this addendum (specified when their turn comes)

Task 20 (merge the mesh's draws: far views, about 22 us of render thread a draw), Task 25 (map GPU clock and internal
scale 1.5 while lit, only if Task 24 misses its aim), Task 26 (remove `FF7_LOAD_BOOST`: measured, not wanted), Task 27
(long freezes: no card reads in the mixer, log text in memory, fewer fsyncs, a watcher in test builds), Task 28 (the mesh
stays loaded between visits: 6-7 s after every battle today).

## Addendum 12 (2026-12-22, after Q-S1c-14 and Q-S1c-16 boot 1): the CPU boost goes; long freezes get smaller and get a name

### Task 26: Remove `FF7_LOAD_BOOST` [nx only]

Q-S1c-14 measured 10-15 ms a battle entry and about 60 ms a field load, and its meter has a fault. The owner prefers steady
frames to shorter loads. Remove all of Task 21 (commits d86573a, 7311264, 7f74147): the rules (`nx_boost*`), the calls, the
knob, the FF7_PERF lines and hitch columns, `perf_report.py`'s sections, the tests, the hooks in `mode_hook.cpp`,
`boosters.cpp`, `patch_recomp.cpp`, `nx_main.c` and `nx_frames.*`, and the notes. The battle clock (Task 14) and everything
added since stay exactly as they are; what Task 21 changed in shared code for its own sake goes back.
- Queue entry Q-S1c-14 stays as history (closed). The knob's row and the section in NX_NOTES go; one sentence says what
  was measured and why it is gone.
- `perf_report.py` still reads old logs that hold boost lines without failing (it may ignore them): a test.
- **Check:** `git grep -iE 'LOAD_BOOST|nx_boost|perf_boost'` finds only the plan, the queue's history and the note; nx pure
  tests, nx_check fast, both Switch builds, exit guard, A57 scan, cache-key diff.
- **Commit:** "nx: the CPU boost on stalled frames is gone (measured, little gain)".

### Task 27: Long freezes: smaller, and named by the next log [nx, FFNx patch if needed]

On Switch 1 two of ten runs froze for 0.3-1.7 s, several threads one after the other, with the cores idle. The cause is
below the process and not proven. `.superpowers/sdd/s1c/analysis-freezes.md` (local) has the evidence. Two commits.

**A. Fewer and shorter waits on the card (every build):**
1. The FILE that vgmstream reopens (`dup` + `fdopen`) gets the 64 KB buffer of `FF7_READ_BUF_KB`, so a refill in the mixer is
   one card request and not 32.
2. ff7.log, FFNx.log and nx.log are synced to the card only when something new was written since the last sync, and in play
   every 5 s, not every second. Boot, teardown, fatal lines and the crash path stay immediate and synced as today.
3. No sync while nx.log's mutex is held: write under it, sync after it; closing waits for a sync in progress.
4. Written files are flushed before `fclose`, so the card write is not made under newlib's file-list lock.
5. FFNx's `debug_print` does not flush on the calling thread in play; the periodic sync covers it, the crash path writes it.
6. A gap in the sound is counted by time (the output ran dry for longer than what was queued), not only when all four
   buffers are done in one pass.

**B. A freeze watcher (only with `FF7_PERF=1`):**
1. One thread, made at boot and joined in the teardown with the other test threads, wakes every 50 ms and looks at three
   counters: the game thread's frames, the render thread's, the mixer's blocks. When one stands still for 300 ms, and again
   at 800 ms, it takes a picture; at most 20 a run, each tagged with the game mode.
2. The picture: every registered thread and the main thread is paused in turn (`svcSetThreadActivity`), its pc, lr, sp and fp
   read (`svcGetThreadContext3`), up to 12 return addresses walked inside its stack bounds, and resumed. While a thread is
   paused: no malloc, no printf, no lock. Text is made later, by the main thread, with the next 5 s window. A failed call
   (a missing permission) turns the watcher off with one line; it can never leave a thread paused.
3. Card calls are timed on every thread (a copy of the `sdmc` device table entry with timed open, read, write, close, stat and
   sync): count and longest per window and thread, with the file of the longest.
4. A script in `tools/nx/` turns the addresses into names with the card's ELF.

- **Exit path:** the rules of the Global Constraints hold: no code after the atexit handlers, no new `--wrap`, the watcher is
  joined before teardown touches what it reads, and the device table is put back before the exit.
- **Tests:** the stall rule, the stack walk (bounds, a broken chain, a loop), the gap count, the sync rule (nothing new: no
  sync) as pure functions; the headless run's logs are complete after a normal exit and after a forced crash.
- **Check:** as the other tasks. **Queue:** no session of its own: the watcher runs in every later FF7_PERF run; add how to
  read a picture.
- **Commits:** "nx: logs and music reads wait less on the card", "nx: a freeze watcher in test runs".

## Addendum 13 (2026-12-22): a heavy external world mesh at 60 FPS at every camera angle [FFNx and bgfx patches]

Basis: `.superpowers/sdd/s1c/analysis-gaia-60.md` (local; counts from a real mod's files and a rebuilt camera that matches
three recorded frames). At far views the render thread needs 0.7 ms + 22.7 us a draw, and about 1,070 pieces are drawn for
the picture of which about 45 reach a pixel. Task 20 as written above (joining per map block) is dropped: it leaves 470-740
picture draws. Tasks 29 and 30 replace it. Everything comes from the mesh's own data: no mod is named, no setting is needed.
Every step has a knob that works on both consoles.

| Far views, draws in both passes and 52 others | mean | p90 | worst |
|---|---|---|---|
| today | 1,290 | 1,837 | 2,219 |
| Task 29 | 429 | 624 | 854 |
| Tasks 29 and 30 | 209 | 263 | 323 |

### Task 29: Pieces behind the world's bend are not drawn [FFNx patch]

Knob `FF7_WORLDMESH_HORIZON`: 1 (default, both consoles), 0 off; one line.
1. The test of the analysis' section 4: once a frame a table (heading by height) of the level distance past which everything
   up to that height is hidden behind the bend; per piece the nearest corner's distance, the box's top and the headings it
   spans. Pure functions in a header beside `ff7_world_cull.h`. It uses the shaders' own bend (radius, the camera's up axis),
   and it is only for the picture pass; the shadow pass keeps Task 19's test.
2. **It must be safe for a whole box,** not only for the points sampled in the analysis: derive a bound with its margin, write it
   down in the header, and let the test try to break it (random cameras, boxes, tall and thin ones, near the seams of the
   table) against sight lines through the shader's arithmetic. A piece that could show one pixel is kept.
3. It needs closed ground. The mesh is sampled once at load; when ground is missing, or the map is not the overworld, the test
   is off with one line. The lowest ground height comes from the mesh.
4. A camera inside a hill: scraps of far land that show through the ground today go. Accepted; say it in the notes.
- **Tests:** the pure tests above with mutants of the bound; `wmesh kept` in the headless map runs; frames recorded with
  Task 24's recorder at usual, far and turning views, replayed with the knob at 0 and 1: identical pixels when the camera is above ground.
- **Commit:** "nx: external world meshes skip what the world's bend hides".

### Task 30: Neighbouring visible pieces become one draw [FFNx patch]

Knob `FF7_WORLDMESH_MERGE`: 1 (default, both consoles), 0 off; one line. After Task 29.
1. At load the index buffer is sorted by texture, double-sidedness, then place (Morton order), with global vertex numbers, so
   that every draw has vertex base 0.
2. Each frame every piece is tested as before; then, per copy of the world, the sorted list is walked and neighbours are joined
   while texture and sides match and the gap is at most 128 triangles. A gap may only hold pieces that FFNx's own tests keep
   for that copy. Both passes.
3. All shadow draws first, then all picture draws. All uniforms are set before the first draw of each pass (bgfx replays the
   views separately), `worldView` once per copy and pass. State, texture and layout are not set again when they have not changed,
   where bgfx's interface allows it without a bgfx change.
4. Pieces with a texture that has part transparent pixels, without a material, or with bad indices stay single and in file
   order. Animated and mod-replaced textures are looked up when drawn.
5. Task 24's choice of program stays per draw; a joined draw holds pieces that would all take the same program.
- **Tests:** the sorted list holds every source triangle exactly once; the joining rule as a pure function (gaps, copies, seams of
  texture and sides, singles); draws per pass, vertex base and uniform counts in the headless run; replayed pictures the same
  but for pixels where two surfaces lie at the same depth (count them).
- **Aim:** under 330 draws in both passes at the worst far view of the headless runs, about 210 on average.
- **Commit:** "nx: external world meshes are drawn in joined ranges".

### Task 31: The overlay does not make 8 MB of buffers every frame [bgfx patch, OpenGL ES]

bgfx deletes and makes its transient vertex and index buffers (6 + 2 MB) in each frame that uses one. The quick menu, booster
icons, banners and the `alt` label are the users; the lit test run paid about 5.9 ms a frame, probably for this [inferred].
A ring of buffers as `FF7_GL_BUFRING` does for dynamic ones, only the used bytes uploaded. Knob `FF7_GL_TRANSIENT_RING`: 1 on
Switch 1, 0 off; one line. Tests as nx-0007's; a count of buffer creations a frame in FF7_PERF's res line.
**Commit:** "nx: bgfx's transient buffers go through a ring on Switch 1".

### Task 28: The external world mesh stays loaded between visits [FFNx patch]

After each battle or town the mesh is read and uploaded again: 2.7 s on the game thread and 3.9 s on the render thread, in 359
texture creations of about 11 ms each.
1. Leaving the map keeps the textures, buffers, bounds and index ranges. CPU copies not needed for drawing are freed after the
   upload. Key: the list of files (map type, story steps) and the mod they come from; another key unloads, then loads. A save
   state loaded into the map goes through the same check.
2. Limits: the kept memory is counted and said in one line; when an allocation for it would leave less than a safe reserve (say which,
   from the FF7_PERF memory lines) the mesh is not kept, with one line. Destroyed in the renderer's shutdown, before bgfx goes down.
3. Find out why one 56 KB texture takes 11 ms to create (each mip level is an upload of its own). If a small change in our bgfx or
   FFNx patches fixes it, make it: it also shortens the first entry and field loads with mod textures. Otherwise report it.
Knob `FF7_WORLDMESH_KEEP`: 1 (default, both consoles), 0 off; one line.
- **Tests:** the key as a pure function; a headless run map, field or battle, map: one load line; a second load after a story step
  or a map type change; memory after ten visits does not grow.
- **Commit:** "nx: external world meshes stay loaded between visits".

**Check (every task of this addendum):** nx pure tests, nx_check fast, headless map runs (mesh lit, mesh unlit, stock) and the field
run with the knob at 1 and 0, the Switch 1 game build with its A57 scan and exit guard, the Switch 2 link, the cache-key
diff, the patch series on a fresh clone.

**Queue Q-S1c-17 (with Q-S1c-16's boots 2 to 4, one card):** the mesh mod with lighting on, no `alt`: the usual walk, a slow full
turn, two minutes looking at the horizon while walking and turning, a battle and back (the return's length), a town and back;
then a short boot with `FF7_WORLDMESH_HORIZON=0` and `FF7_WORLDMESH_MERGE=0`. Read `draws`, `rt submit` (0.7 + 0.0227 x draws
expected), `gpu`, `undrawn`. Over 9 in `gpu` at the horizon: 384 MHz on the map while lit, then opaque pieces without blending.

**Order:** 29, 30, 31, 28, then 27.

## Addendum 14 (2026-12-22): texture uploads [Switch 1]

Basis: `.superpowers/sdd/s1c/analysis-texture-uploads.md` (local). The driver makes and destroys a buffer of its own for every
upload, each mip level included: about 1.25 ms each at an external mesh's load (about 3,050 uploads, 3.9 s), about 0.85 ms a
field texture. The work and its clean-up spill into the two frames after a field's load (56-60 ms each). These replace item 3
of Task 28.

### Task 33: A load's uploads end inside the load frame [FFNx and bgfx patches, OpenGL ES]

Knob `FF7_GL_LOAD_DRAIN`: 1 on Switch 1, 0 off; one line.
1. bgfx counts the textures and bytes made in a batch of resource commands. At 8 textures or 2 MB, a `glFinish` at the batch's end.
2. FFNx, after such a frame, sends one `BGFX_FRAME_FLUSH` frame, so the game waits for the load's render frame there and nothing
   is presented. Never in the quick menu's held frame, a movie or a save state's restore.
3. FF7_PERF: the drain's count and ms on the hitch line.
- **Tests:** the rule as a pure function; the headless field run draws the same frames; no drain in steady play.
- **Expected:** the first frame after a field's load 57 -> about 17-20 ms, the second about 21-30, the load 50-85 ms longer.
- **Commit:** "nx: a load's texture uploads end inside the load frame".

### Task 32: The driver's buffers are used again [Switch 1; our own copy of one libdrm_nouveau file]

Knob `FF7_GL_BOCACHE`: 1 on Switch 1, 0 off (the library's behaviour); one line.
1. `nouveau.c` of the installed libdrm_nouveau version (MIT; keep its notice, add the licence to the kit's set), compiled into the
   port in place of the archive's object, without `--wrap`. A build check fails when the installed library is another version.
2. Deleted buffers that are ours (not imported, not the screen's) go into a pool by size, kind and flags with their fence. A new
   buffer takes the oldest match whose fence has passed. Never before that: the one way to show a wrong texture. Cleared
   when the caller could see old contents, staging buffers excepted.
3. bgfx flushes after about every 32 uploads or 2 MB, so finished buffers come back within one batch.
4. Caps: 16 MB of staging buffers, 32 MB of others; less when memory is short; one line when a cap is met the first time. A lock.
   The pool is emptied when the device is destroyed, before the address space closes; nothing after `atexit`.
5. Counters with FF7_PERF: new, delete, hits, misses and their ms on the `res` line, at knob 0 too.
- **Tests:** the pool against stub nv calls on the Mac (no reuse before the fence, caps, all freed at the end, threads); the
  exit-path guard; the archive's object is not linked twice.
- **Expected:** an external mesh's textures 3.9 -> about 0.6 s, a field's textures 48 -> 10-22 ms.
- **Commit:** "nx: the OpenGL driver's buffers are used again on Switch 1".

**Queue Q-S1c-18:** knobs 0 and 1 of both: the first map entry, a battle and back, three first visits to fields, three returns; look for
wrong or flickering textures right after a change of place; leave to hbmenu and start again, twice.
**Order:** 33 before 32 (small, and judged alone), both after Task 28.

## Addendum 15 (2026-12-22): towns and fields [nx; no lift or compile key]

Basis: `.superpowers/sdd/s1c/analysis-town-game-thread.md` (local). In Kalm the game thread needs about 14.8 ms for a drawn frame
and 10.2 for one the catch-up skips, so the town is on the edge of 60. The two compact parts are the background's tile
vertices and the bones' matrix functions. Both get Task 22's method: bit-exact native code, a hash of the guest bytes
before use, the lifted function as the fallback with one line, a knob, a check mode for the Mac run.

### Task 34: Field tiles run natively, and the log splits a field's frame [nx, FFNx patch]

1. **Counters first (FF7_PERF, mode 0 only):** `| field tiles <n> <ms> models <n>/<parts> <ms> draw <ms> undrawn <ms>` on the
   frame line. `draw`: FFNx's share, taken out of `models`. `undrawn`: average work of a frame the catch-up did not draw.
   `tools/nx/perf_report.py` reads it.
2. **Native 0x6465FB** (four vertices a tile) and **0x6464BA** inside FFNx's two layer functions. Every tile is still
   taken. Every byte the game can read afterwards is the same: arrays, counters, and any register, flag or x87 state a caller reads.
3. **Knob `FF7_FIELD_NATIVE`:** 1 by default, 0 = lifted, `alt` = every 10 s in turn, named on the screen as `FF7_LIGHT_LEAN=alt`
   does; one line. Task 35 uses the same knob.
- **Tests:** native against lifted on random and recorded inputs, every output byte; the byte check and its fallback; the knob.
- **Expected:** 1.5-2.5 ms less in Kalm, 0.5-3.5 by field [inferred].
- **Commits:** "nx: the perf log splits a field's frame", "nx: field background tiles run natively".

### Task 35: The engine's matrix functions run natively [nx]

1. **Native 0x66CC3B** (4x3 product), **0x66C56E** (3x3 product, without its two clock reads if nothing reads what they feed),
   **0x67A5AF** (light matrix), **0x683B33** (a bone's rotation). They are engine code: in place in fields, battles and every other
   mode. Exact as in Task 34, aliased arguments (the result written over an input) included.
2. The check mode covers a field, a battle and the world map in the headless runs.
- **Expected:** 2-3 ms less in Kalm; battles and mods' models gain too [inferred].
- **Commit:** "nx: the engine's matrix functions run natively".

**Check (both):** nx pure tests, nx_check fast, headless field, battle and map runs with the knob at 1 and 0 and with the check
mode on, instruction counts before and after, the Switch 1 game build with its A57 scan and exit guard, the Switch 2 link,
the cache-key diff.

**Queue Q-S1c-19** (lighting on, `FF7_FIELD_NATIVE=alt` for the first boot, about 4 minutes in Kalm): stand at the entrance for 20 s, walk
round the square for 40 s, go into a house and come out, 20 s each; look for gaps or flicker in the background and wrong limbs. Aim: `work`
at 11 ms or less in the native turns. If `models` is mostly `draw`, FFNx's uniforms per draw come next.

**Order:** after Tasks 28, 33 and 32; before Task 27.

## Addendum 16 (2026-12-22, after Q-S1c-17): the lit world map gets the battle clock [Switch 1]

Q-S1c-17 (external mesh, lighting on): 60 looking at the horizon, 1.64% of 7,642 map frames over 25 ms, loads included. In the late
windows the GPU column reads 9.3-10.1 on average and up to 13.8 (x 1.63 = real ms) at 307 MHz, with 5-6 ms of submit: the GPU is the
only limit left. With lighting off 0.43% were late: no change needed there.

### Task 36: `FF7_BATTLE_CLOCK`'s rule also holds on the world map while Advanced lighting draws it [nx]

1. Handheld, mode world map, Advanced lighting on: 384 MHz, boosted to 460.8 while frames run late, back to 384 after 5 s, by the
   same rule and code as in battles. Lighting off, or docked: stock, as today. Leaving the map (field, menu, movie) sets stock
   at once; map to battle and back does not pass through stock if that would cost two changes in a row.
2. Knob `FF7_MAP_CLOCK`: the same values as `FF7_BATTLE_CLOCK` (2 on Switch 1; 1 no boost; 0 off), one line. Off while
   `FF7_PERF_APM_ALT` is set. One summary line per visit, as a battle has.
3. A load (first entry, a mesh load) must not count as late frames and must not boost. Every exit path sets stock back, as today.
4. The user-facing docs say in a sentence that the port raises the GPU clock in handheld battles and on the lit map, inside the
   console's own official modes.
- **Tests:** the rule as a pure function: battle, map lit, map unlit, docked, map to battle to map, a load, the knobs; the exit paths' stock
  restore. `perf_report.py` sums map visits.
- **Queue:** in Q-S1c-18's first boot: the horizon walk again. Aim: under 1% of map frames over 25 ms without the loads.
- **Commit:** "nx: the lit world map uses the battle clock on Switch 1".

## Addendum 17 (2026-12-22, after Q-S1c-18): frames keep a fixed distance from the screen's refresh [Switch 1]

Q-S1c-18, boot 1: everything passed; the tester saw minor skips in stretches while circling the camera at the horizon. The log has almost every
frame on time. The limiter runs at the display's own 60.00 Hz (no drift: under 6 ppm over 35 s) but nothing ties its phase to the refresh: a long
stop sets it by chance, and it stays. In a bad phase a small swing in CPU or GPU time can miss a refresh. Not proven as the cause: whether a
late picture is dropped or only delayed is not known, and the log cannot show repeats. So: measure, test side by side, then choose the default.

### Task 37: The log counts repeated refreshes, and a phase lock for the frame limiter [nx; FFNx and bgfx patches]

1. **The refresh's phase:** libnx's `viGetDisplayVsyncEvent`, sampled by the main thread's pump: a few samples every few seconds and soon after a
   long stop, under 0.1 s of waiting per 5 s. The display opened for it stays open (libnx closes a display by its number, which the game's window shares); the
   event's handle is closed at the game's teardown, before the exit. No IPC session across `__appExit`, no new thread, no code after atexit.
2. **Each frame's queue call** is stamped around `eglSwapBuffers` in bgfx's own flip (a bgfx patch), **not** by a new `--wrap` (Global Constraints).
3. **Log (FF7_PERF):** `| refresh ok <n> repeat <n> double <n> margin <avg>/<min>` on the mode line, and `gpu late <n>` if the fence of the frame before
   can be read cheaply. `tools/nx/perf_report.py` reads it. Only intervals of a mode paced at 60, 30 or 15 count.
4. **The lock:** a pure rule (`src/host/ff7_pace.h`): the limiter's grid moves by up to 0.05 ms a frame until the queue call lands 4 ms after a refresh;
   after a long stop it may jump at once. Only while the limiter banks. Off, with one line, when the refresh is more than 0.3% from 60 Hz, when samples
   disagree by more than 0.5 ms, or when the event cannot be had. Never in movies or at speeds other than normal.
5. **Knob `FF7_PACE`:** 0 off (the default until the console has answered), 1 lock, `alt` = 10 s turns of `lock` and `edge` (`edge` holds the queue call 1 ms
   before a refresh on purpose), named on the screen like the other turns; the first second of a turn is not counted. One line. Switch 1 only;
   on Switch 2 the knob is ignored with a line (its window has VRR; a TV is a later question).
- **Tests:** the rule from every start phase (settled within 3 s, never over 0.05 ms a frame, holds through 25 and 200 ms frames, off at 40, 50, 59 Hz,
  right at 30 and 15 FPS); the counter on made-up tick lists; the model of the analysis as a C test with both flip rules; the report script; the exit guard;
  headless with the knob at 0: the same frames as before.
- **Queue Q-S1c-20:** `FF7_PACE=alt`, the horizon, circling the camera for two minutes: in which turns does it skip? Skips in `edge` only: `1` becomes the
  default. The same in both: the phase is not the cause; next are the single 11-15 ms submits (core sharing).
- **Commits:** "nx: the perf log counts repeated refreshes", "nx: a phase lock for the frame limiter (FF7_PACE)".
- **Analysis:** `.superpowers/sdd/s1c/analysis-frame-pacing.md`. **Order:** after Task 35, before Task 27.

## Addendum 18 (2026-12-23, after Q-S1c-20): the lock aims at the GPU's end, not at the queue call [Switch 1]

Q-S1c-20, boot 1: the tester saw skips only in `LOCK` turns and never in `EDGE` ones. The log explains it. The buffer goes to the display's
queue with the GPU's fence; the picture is shown at the first refresh after the GPU is done. At the horizon the GPU takes 11-13 ms from about the
queue call on. `LOCK` (queue call 4 ms after a refresh) therefore put the GPU's end 0.1-1.6 ms before the next refresh, the worst place; `EDGE`
(15.7 ms) put it about 11 ms after one, with room on both sides. The repeats counted at the queue call (5-13 per 5 s in `EDGE`) were not visible. A check against four logs
(`.superpowers/sdd/s1c/analysis-gpu-end.md`, local) adds: the system takes one picture a refresh at a fixed moment, and one that is done late is replaced by the
next; a picture in reserve hides both (the runs without skips had one, by chance). Keeping a reserve on purpose costs 8-13 ms more delay and does not work at 30 FPS: not built now.

### Task 38: The frames are held by when the GPU is done [nx; bgfx nx-0012]
1. **The GPU's end.** `patches/bgfx/nx-0012-gl-gpu-end.patch`: `bgfx_nx_gl_frame` (the frame number, set at the start of the submit) and a callback `bgfx_nx_gpu_done(frame, begin, end)` in `TimerQueryGL::update()`, for the whole-frame result only (`BGFX_CONFIG_MAX_VIEWS`). `ff7_refresh.c`, render thread: a ring of 8 frames (number, queue call, two waiting, refreshes per picture, mode); the callback completes them in order. Installed with FF7_PERF or FF7_PACE.
2. **The clocks** (`src/nx/nx_refresh.c`, main thread, at each round of samples): `nvGpuGetTimestamp` between two `armGetSystemTick`; best of 3; refused over 0.1 ms. End on the CPU's clock = tick + (end - gpu) / 32. Read again after HOME, sleep, a dock change. Not before the first queue call, not after `exiting`. A new offset over 0.2 ms from the old: one line. If the call fails: one line with its result, and the end is max(queue call - 0.3 ms, last end) + (end - begin) / 32.
3. **What is seen** (`ff7_refresh.h`, pure): refresh shown = first one after the later of queue call and GPU's end; with two waiting at least the one after the last picture's; never before the last one's. More than one picture's refreshes later: `repeat`. The same as the last one's: `lost`. Stops, jumps and other rates are left out as today.
4. **The lock** (`ff7_pace.h`): `FF7_PACE_LOCK_MS` 6.0, `FF7_PACE_EDGE_MS` 0.0, both for the GPU's end. Wanted place of the queue call = that minus the average of (end - queue call), within a refresh. Average: the first 8 frames plain, then 1/60; times over 33 ms not counted. Steps 0.05 ms, jumps later only, the full-queue rule: unchanged. No timer query or fewer than 8 results: off, one line.
5. **`alt`:** LOCK and EDGE by item 4. Labels, NOT HELD and OFF as they are; NOT HELD goes by the average end, over 3 ms from its place for most of half a second (single GPU frames swing more than 1.5).
6. **Log.** Frame line, in place of `refresh ...`: `| shown ok N repeat N lost N room A/MIN early A/MIN queue A start A two N gpu late N` (room: GPU's end to the refresh shown at; early: from the refresh before; queue: queue call after a refresh; start: GPU's begin after the queue call; two: calls with two waiting). ff7.log, per turn: `[pace] LOCK over: 540 pictures, 0 repeats, 0 lost; GPU done 6.2 ms after a refresh (2.9 to 12.1)`. Per repeat (60 in a run): turn, seconds into it, GPU ms, queue call, end, two waiting. `perf_report.py` reads old and new.
7. **Tests.** `test_refresh.c`: item 3 with made-up lists (good, late and replaced, two waiting, 30 and 15 FPS, a stop). `test_pace.c`: `model.py`'s compositor (replace; latch 10, 12, 14) with the averages and maxima of section 1: today's rule gives at least 3 per 5 s in LOCK on average and 0 in window 514; the new one 0 a minute at 8, 9.5 and 13.0/10.9 and at steps of 5 ms (no work spikes), and at least 5 per EDGE turn at 60 FPS. Window 514 starts with one picture in reserve (`model.py`: `stall=2`). **If the old rule does not give that, stop and report.** Also: the clock relation (a failed call, a jump of the offset), a GPU time that never comes. `test_perf_report.py`: both formats. The exit and session guards pass.
8. **Not built:** the reserve (section 4).
- **Default:** 0 until the tester has seen `alt`. Skips in EDGE only, and at most 3 repeats a minute counted in LOCK: `1` (then also Task 37's M3). Skips in EDGE only but more counted in LOCK: `1`, and the reserve is the next task. Skips in both: stop, read the repeat lines.
- **Queue Q-S1c-21:** section 5's run, `FF7_PACE=alt`, FF7_PERF=1.
- **Commit:** "nx: the frame limiter's lock goes by when the GPU is done".
