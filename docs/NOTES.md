# Notes

## 2026-11-07
- Project created. Plan: recompile `ff7\resources\ff7_1.02\ff7_en` (32-bit 1.02 US) with sp00nznet/pcrecomp, Android host from codepdbh/nfsu2-recompiled, renderer = FFNx built natively.
- Game source: `C:\Users\%USERNAME%\Downloads\7thHeavenAndroid\FF7\FINAL FANTASY VII` (not a Steam library). Imported with `tools/import_game.py`; `game/data` is a junction to `ff7\workingdir\data`.
- `ff7_en` (1.02 US, sha1 ac306ae92615af75ff36bba6347c67ca1284151d): x86-32, base 0x400000, entry 0x40B6E0, sections .text/.rdata/.data/.rsrc/.dotemu (import table lives in .dotemu, shorter on disk than in memory). No SteamStub. Imports WINMM, KERNEL32, USER32, GDI32, ole32, OPENGL32, DSOUND, DINPUT, DDRAW, MSACM32 and AF3DN.P (6 functions) directly.
- 2026 data layout: per-language kernel/battle/movies under `data/lang-xx/`; music in `music/` and `music_ogg/`.
- Toolchain: JDK 17 (`C:\Program Files\Microsoft\jdk-17.0.21.21-hotspot`), Android SDK at `%LOCALAPPDATA%\Android\Sdk` with NDK 28.2.13676358 (clang 19), CMake 3.30.5, build-tools 35, platform 35, adb 1.0.41. Python: pefile, unicorn, capstone installed.
- pcrecomp + 14 NFSU2 patches apply cleanly on 35548b8.
- Toolkit self-test (user approved running cloned code): `source tools/vsenv.sh x64; RECOMP_CC=clang py tools/lift/difftest.py` in `external/pcrecomp` → **246/246 match Unicorn, 0 failures**. Two cases (`sbb.idiom`, `span.carry.default`) report FIXED: the NFSU2 patches corrected divergences upstream still marks `known=`. Compiler: LLVM clang + VS 2022 Build Tools 14.44 link.
- **M0 exit met.** Next: M1 (catalog + lift `ff7_en`, Windows x64 host, FFNx linked as AF3DN.P).

## 2026-11-07 (M1 start)
- Catalog: 25,257 functions in 168 s (49/50 FFNx seeds are entries; `cdcheck` 0x408FF3 is a patch site inside 0x408FA6, correctly not an entry).
- Lift: 0 failures, 9.87 M lines in 64 files (520 MB), 68 s. 37 unimplemented instructions (`insb/sti/cli/iretd/int/aaa/arpl/into`) in 7 data-as-code "functions": 0x6338E2, 0x65181D, 0x6CFFD5, 0x6CFFFF, 0x6D0000, 0x76ABA8 and 0x7B3A1A..0x7B3C55. They stop with a named RECOMP_UNIMPL if ever reached.
- Whole lift compiles for aarch64 (NDK clang 19, -O1, RECOMP_FLAT_MEMORY) once `src/host/portable_guest.h` is force-included (portable rdtsc/cpuid, from NFSU2's arm64_guest.h).
- Host decision: pcrecomp win32hle (portable shim registry) + flat memory. Guest image at its real VAs (0x400000+), guest heap in a low arena. FFNx will use a 32-bit guest-pointer type for game-struct pointer fields (590 in ff7.h).
- win32hle allocated guest-visible memory with host malloc (above 4 GB on arm64). Patch 0015 adds `guest_alloc.c` (first-fit low arena, MAP_FIXED_NOREPLACE) and routes Heap*/Local*/Global*/VirtualAlloc/TIB/guest stacks/DIBs through it.
- `tests/probe_lowmem`: checks the Thor can map [0x400000, 0x80000000) 1:1. Waiting on the device (adb shows none yet).
- Dev loop: headless NDK binaries run over `adb shell` on the Thor (user's choice; no WSL on this PC).

## 2026-11-07 (M1: first device boots, AYN Thor QCS8550 / Android 13)
- tests/probe_lowmem PASS on the Thor: [0x400000,0x80000000) maps 1:1 (mmap_min_addr 0x8000). Flat memory is viable.
- Guest layout: image 0x400000-0xB6F000; guest heap arena 0x10000000-0x60000000; VirtualAlloc region 0x60000000-0x70000000; win32hle shim VAs 0x7F000000+.
- Loop: tools/build_headless.sh -> tools/run_device.sh (strip, adb push, run 120 s, logs/device-N.log). Each missing import stops with its name.
- Boot reached, in order: CRT init (heaps, TLS, CS, locale, env), WinMain, dotemuReg config reads, swap check, APP.LOG, timing loop (~1.2 M timeGetTime calls), window creation, DirectDraw enumerate/create, IDirect3D QI (refused, as intended with the custom driver), exclusive 640x480x16, primary+back surfaces, colour key.
- Fixes found on device: CRT small-block heap needs 64 KB-aligned VirtualAlloc (ff7_virtual.c); GetCommandLineA/GetEnvironmentStrings returned host statics above 4 GB (now guest copies); win32hle reported install C:\FURY3X (now C:\FF7); GlobalMemoryStatus without swap made FF7 refuse to start.
- The SIGSEGV "in CRT _write (0x0040F250)" was really in its caller (g_cur_func is only set on entry): FF7 loads AF3DN.P with LoadLibraryA and looks up new_dll_graphics_driver with GetProcAddress, our GetProcAddress said NULL, the game logged the failure to APP.LOG and then used the NULL driver. GetProcAddress now resolves any registered shim by name.
- With the driver found, FF7 skips the DirectDraw path entirely (that was its fallback) and calls new_dll_graphics_driver right after configuration. **Pre-renderer boot complete on device: the run ends at the renderer boundary (exit 93, the deliberate STOP).** Next M1 step: FFNx as the driver.
- Entry-trace build: `bash tools/build_headless.sh --trace` + `bash tools/run_device.sh --trace` (src/host/ff7_trace.c ring, printed on crash/STOP).
- Heredoc gotcha hit again (bash turned backslash-n escapes into real newlines in a py heredoc): all edits now via Edit/Write tools.

## 2026-11-07 (FFNx port, step 1: the bridge)
- Design written: docs/FFNX_PORT.md (gptr/gfn/guest_export, entry overrides, call-site slots, code-patch manifest, staged A/B/C).
- FFNx boundary measured: 785 replace_function/call, 640 code/data patches, 1029 code-walking reads, 958+101 externals, 717 FFNx->game calls, ~590 game-struct pointer members, 53 driver callbacks (240-byte table).
- 32-bit layouts measured with clang-cl -m32 on FFNx's own ff7.h (tools/ffnx_layout.cpp, tools/ffnx_driver_offsets.py -> src/ffnx_bridge/driver_table.inc): game_obj.externals +0xA8C, externals.assert_malloc +4.
- src/ffnx_bridge/guest_abi.h: gptr<T> (4-byte guest pointer), gcall/gfn (guest calls capturing eax/edx/st0, registers restored), guest_export<F> (native function as a cdecl/stdcall guest-callable shim).
- Device selftest (FF7_BRIDGE_SELFTEST=1) 10/10 PASS: native C++ called the game's lifted malloc/free via game_obj->externals (block 0x60000D30, in the CRT small-block heap inside our VirtualAlloc region), gptr round trip, int/float/pointer exports, stack balanced.
- new_dll_graphics_driver is now the bridge's export; it returns a 240-byte guest driver table of named stubs. The game's first driver call is gfx::lock (0x00660540): without FFNx's create_window hook, init has not been called yet -- on Windows FFNx's DllMain replaces create_window, which is where the driver init runs.

## 2026-11-07 (FFNx port, step 2: app shell + bgfx on the Thor)
- bgfx/bx/bimg: FFNx's forks at its pinned commits (julianxhokaxhiu/{bx c999742, bimg 671fe06, bgfx 1f93b90}), built from the amalgamated sources by cmake/bgfx.cmake (Vulkan on, FFNx's BGFX_CONFIG sizes; bimg needs the vendored astc-encoder). tests/bgfx_smoke on the Thor: "renderers compiled in: Noop Vulkan", init PASS.
- The fork differs from upstream: resolution lives in Init::swapChain, there is no bgfx/platform.h.
- android/: minimal app com.ff7recomp (Java GameActivity + SurfaceView, landscape fullscreen), libff7.so = cmake/ff7core.cmake (lift + win32hle + HLE + bridge) + bgfx + src/android/ff7_android_main.cpp (JNI, stdout/stderr -> logcat tag FF7Recomp + files/ff7.log, game on a 64 MB-stack thread). Gradle 8.9 / AGP 8.7.3 / NDK 28.2; local.properties needs forward slashes.
- Game files for the app: /sdcard/Android/data/com.ff7recomp/files/game (adb push works there).
- ART owns parts of the low 4 GB inside an app process (dalvik-main 0x12C00000-0x32C00000, boot image from ~0x6FF00000): first app run failed to reserve the arena. New layout: arena 0x33000000-0x5B000000, VirtualAlloc 0x5B000000-0x6B000000 (image stays at 0x400000). Headless runner works with it too.
- **On device, in the APK:** lifted game boots in ~1 s, bgfx Vulkan comes up at 1920x1080 on the game thread, the driver table is handed over, and the screen shows "stopped at gfx::lock: not ported yet" (logs/app-run-2.png). Driver stubs now park the game thread with an on-screen status in the app, exit 93 headless.

## 2026-11-07 (FFNx port, step 3: FFNx compiling for arm64)
- tools/ffnx_port.py (run by setup after patches/ffnx/*):
  - gptr: common_imports.h, common.h, ff7.h, ff8.h game structs -> gptr/gfn members (513 pointers, 478 fn pointers); host tables (externals) keep native data pointers, but T** become gptr<T>* (host pointer to a 4-byte guest cell), std::span<T*> -> std::span<gptr<T>>, LP* pointer typedefs handled.
  - casts: ff7_data.h/ff8_data.cpp `(T **)get_absolute_value(...)` -> `(gptr<T> *)` (114 sites), skipping fn-pointer parameter lists.
  - overrides: src/ffnx_port/override/patch.h replaces FFNx's (typed replace_* templates).
- tools/ffnx_layout_check.py: pristine FFNx headers built for x86 -> src/ffnx_port/layout_asserts.cpp: 154 sizes + 338 offsets, all hold on arm64 (one bug found and fixed: members with `= nullptr` initialisers).
- src/ffnx_port/patch_recomp.cpp: FFNx's patch API with recomp semantics -- hooks recorded (installed later as entry overrides / call-site slots), .text writes recorded for the re-lift manifest, data writes effective; ffnx_recomp_report / ffnx_recomp_write_manifest.
- Shims in src/ffnx_port/include: windows.h (fixed widths, 32-bit handles, VK codes, WNDCLASSA 40 bytes), ddraw.h (DDSURFACEDESC 108, DDCAPS_DX5 364), dsound.h, dinput.h, mmsystem.h, DirectXTex.h (DDS mod textures fail loudly until bimg-based), empty Windows-only headers, sys/timeb.h, placeholder FFmpeg headers.
- guest_abi.h grew: gfn from integers/native fns (thunk pool), implicit gfn->uint32_t address, by-value structs, thiscall/stdcall/variadic.
- patches/ffnx/0001: renderer.cpp draws into ff7_platform_window() on Android and skips Windows HDR detection; C-style casts for guest pointers in gl.cpp/ff7_opengl.cpp.
- Design note: FFNx stores its own ExternalMesh* in a game field (polygon_data.field_48, ff7/loaders.cpp `new ExternalMesh`). Pattern for such objects: allocate them in guest memory (placement new on guest_alloc) so the address fits. To do when ff7/loaders.cpp is ported.
- **Compiles for arm64:** gl/texture, gl/gl, gl/deferred, gl/special_case, renderer, cfg, log, image/tim, saveload, ff7_opengl. Not yet: common.cpp (includes every module), image/image.cpp (libpng), utils.cpp (cryptopp), and the modules common.cpp links against.

## 2026-11-07 (FFNx port, step 5: entry overrides)
- Finding: FFNx's common_create_window (its replacement for the game's create_window 0x67692A) is where FFNx installs hooks, inits the renderer/field/world/music/sfx/voice and then calls the game's engine_loop_obj.init and enter_main. Without that one hook the game runs its own create_window, which is why our run reached gfx::lock before init. So entry overrides are needed now, not in a later phase.
- tools/gen_retn_table.py -> generated/recomp/recomp_retn.c: 380 lifted functions end in `ret N` (callee pops), none with mixed ret forms.
- RECOMP_ENTER is redefined in src/host/portable_guest.h (force-included into the lift, no re-lift): one bit test per lifted call against ff7_override_bits; if set, ff7_run_override (src/host/ff7_overrides.c) runs the replacement (shim ABI) and, for a native replacement of a `ret N` game function, pops the N bytes.
- patch_recomp.cpp: replace_function installs overrides (FF7_FFNX_HOOKS=0 = record only, the A/B toggle); unreplace/rereplace toggle them; replace_call/replace_call_function stay recorded until call-site slots exist.
- FFNx replacement functions are effectively cdecl readers: __thiscall appears only on 3 game-function pointers (gfn_thiscall), never on replacements; callee-pop correctness comes from the binary (ret N), not from FFNx annotations.
- Device selftest 15/15: native override of the game's malloc reached via the lifted path, stack balanced, removal restores the original, mid-function sites refused.
- Next: compile common.cpp (Android branch for common_create_window: no Win32 window, size from the platform window), image.cpp (libpng build, Win32 file API -> stdio), utils.cpp (portable SHA-1/MD5), joystick/DirectInput types, FFmpeg log hook; then link FFNx into the APK and let FFNx's own new_dll_graphics_driver/create_window take over from the stub driver.

## 2026-11-07 (dual screen: bottom screen live)
- User asked for Thor dual-screen support like other Thor projects (Cemu/melonDS forks, Fallout 2 CE, RTS ports, EmuLnk dashboards). Planned as M7 in docs/ROADMAP.md (companion panels: party, map, battle, touch command deck, inventory).
- The Thor exposes the bottom screen as display 4 "Screen-2": 1240x1080 landscape, 120 Hz, own touch (EXTERNAL), FLAG_PRESENTATION. Top is display 0 (1920x1080). Screenshots per display: `adb shell screencap -d <id>` with ids 4630946441858561667 (top) / 4630946482288158084 (bottom).
- GameActivity shows a Presentation on the presentation display with its own SurfaceView -> nativeSetCompanionSurface -> ff7_platform_companion_window(). The bring-up display renders it as a second bgfx frame buffer (FFNx's fork: createFrameBuffer(SwapChain)) in view 1. Verified on device: logs/dual-top.png + logs/dual-bottom.png (bottom cleared green from the game thread).

## 2026-11-07 (FFNx port, step 6: the whole renderer core compiles)
- common.cpp compiles for arm64. Its Android branch of common_create_window: no monitors/display modes/Win32 window; size from the app surface; the game's HWND is a win32hle window (RegisterClassA/CreateWindowExA shims) whose WndProc is FFNx's WindowProc through a guest thunk (src/ffnx_port/android_window.cpp); the rest (hooks, renderer init, field/world/music/sfx/voice init, the game's own init + enter_main) is FFNx's code unchanged.
- ffnx_inject_driver stores the guest thunk of FFNx's new_dll_graphics_driver into game_obj.create_gfx_driver (the bridge mechanism, now from FFNx's own code).
- WPARAM/LPARAM/LRESULT are 32-bit in the shim (FFNx's WindowProc is called by the game).
- src/ffnx_port/win32_compat.cpp: FFNx's own Win32 calls on Android (POSIX files, find, paths, time, critical sections; registry/DLLs/extra monitors absent; window calls inert; FFmpeg log no-op until FFmpeg is built).
- src/ffnx_port/ffnx_hash.cpp: MD5/SHA-1 replacing Crypto++ (md5_hash is used by FFNx's save metadata).
- utils.cpp/image.cpp Android branches (no Authenticode, no version resources, UTF-8 file opens, entry point from the mapped PE headers).
- vgmstream: FFNx expects vgmstream's *internal* src/vgmstream.h at <libvgmstream/vgmstream.h> (its port's cmake.patch).
- **All 13 renderer-core files + 6 port files compile for arm64** (cmake/ffnx.cmake default list). Not yet linked: next is resolving the link (modules common.cpp calls: music, sfx, voice, movies, field, world, lighting, ...; libpng; bimg decode), compiling FFNx's shaders to SPIR-V, and calling FFNx's DllMain(DLL_PROCESS_ATTACH) from the host before the game starts.
- Dual screen (M7) bottom-screen swap chain already works from the bring-up display.

## 2026-11-07 (FFNx linked: FF7 plays on the Thor)
- FFNx fully linked into libff7.so: FFmpeg n9.0.2 static (VP8/Vorbis Matroska), bimg decode, SDL/DirectInput-joystick as "no device", FF8/crash-dialog symbols as named stops (tools/ffnx_link_stubs.py). Shaders: bgfx shaderc built with VS2022 Build Tools, 43 SPIR-V shaders pushed to <game>/shaders.
- Boot: ff7_boot runs FFNx's DllMain after mapping the exe (FF7_WITH_FFNX); the game gets FFNx's own new_dll_graphics_driver.
- Game-side HLE added: DirectSound (AAudio mixer), MSACM (MS-ADPCM), DirectInput init, ole32 (no DirectMusic), multimedia timers run on the game thread at its poll points, guest working directory.
- Bridge (guest_abi.h): host const char* -> interned guest copies; FILE* as handles (0xF0000000+); bounce buffers for host structs / scalar out-params / char* strings passed to game functions.
- ffnx_edit_android.py now also rewrites, by pattern: patch_code_dword(addr, (DWORD)&fn) -> ffnx_guest_va (108); native pointers to game functions -> guest::gfn (39). Plus guest-memory placement for data FFNx hands the game (blend modes, keys, texture sets, driver heap, facial vertices).
- FFNx compiled -O2 with -fno-delete-null-pointer-checks -fno-strict-aliasing (MSVC semantics it relies on; clang -O2 removed a null check after &null_ptr[i]).
- **Verified on the Thor:** credits -> title -> New Game -> opening FMV -> Sector 1 station field (walk with the pad) -> first battle to victory -> field menu. OK is Circle = XInput B (PS1/Steam layout). Audio sessions active (not yet checked by ear).
- Tools: run_app.sh, play_newgame.sh, play_to_battle.sh (adb-driven), symbolize.sh, files/env.txt switches (FF7_PATH_TRACE, FF7_WATCHDOG).
- Open: frame rate (39 FPS in credits at -O0 FFNx; 21 after -O2 with the battery at 5% -- remeasure charged, profile with simpleperf); saves; world map/minigames; bottom-screen panels (the FFNx renderer owns bgfx now, so M7 needs a second view in FFNx's renderer); launcher (M4).
- The Thor drains on 900 mA USB while the game runs: test on a proper charger.

## 2026-11-07 (frame rate: FFNx code patches live, 60 FPS works, 120 FPS mode started)
- Found: FFNx's call-site hooks (111 of 205) and all its code patches had no effect in the
  lift (the lifted code never reads its own instruction bytes). Fixed generally:
  pcrecomp patch 0017 (RECOMP_CALL_AT on every direct call; patched-code variants chosen
  by RECOMP_CODE_MATCH; live dword operands anywhere in an instruction) + run_lift.py
  --manifests + a runtime call-site table. Manifests per FFNx frame-rate mode in
  analysis/ffnx_manifests (game bytes: gitignored); tools/refresh_manifests.sh recollects
  them on the device and re-lifts. All 205-255 hooks now live.
- FFNx globals the game reads via code patches: fixed guest block at 0x6B000000.
- **60 FPS mode (ff7_fps_limiter = 3) verified on the Thor**: field 60, battle 60 (vanilla
  15), swirl, menus; route to the first battle and menu without faults.
- 120 FPS mode (ff7_fps_limiter = 4, ours): field/world x4 ticks (FFNx's shift-count
  patches m/2 = log2 m stay exact at x4), battle/menus/minigames as in 60 mode. App asks
  both screens for their 120 Hz mode and votes 120 on its surfaces. State: boots, field
  and menu run, dialogue fixed (divides that rounded a step to 0 are kept at 1 and logged:
  8 sites, text paging/opening, field and world); the FPS counter still reads 60.0 in the
  field -- a remaining 60 cap to find (next: the game's own field limiter as patched, and
  the swapchain's present interval). Battle at x8 (true 120) needs FFNx's battle maths
  reworked (shift counts 2 - m/2 have no value at x8).
- Movies play at their encoded rate (FFNx's movie_fps_ratio supports 30/60 FPS files);
  higher needs interpolated movie files (offline), not a runtime change.
- The Thor drained to 3% during this session on its 900 mA USB supply.

## 2026-11-07 (M4: mod overlay core)
- src/mods: 7th Heaven's IRO archives (all three storage kinds: raw, LZS, LZMA via the LZMA
  SDK decoder; relocated directories; versions 0x10000-0x10002), mod.xml (ConfigOption,
  ModFolder/Conditional with ActiveWhen And/Or/Not/Option/GameLanguage, FFNxConfig,
  Variable; LoadLibrary & co reported as unsupported Windows code), and the overlay itself.
  Semantics follow 7th Heaven's AppWrapper/AppCore (MS-PL; reference checkout in
  external/7th-Heaven): first mod in the profile wins; within a mod, active Conditionals,
  then active ModFolders in mod.xml order, the root only when it declares neither; game
  paths matched relative to data/ (+ data/lang-<lang>/ for the 2026 edition), FFNx's
  mods/Textures/, and the game root.
- Hook: hle_host_path (every open by the game and by FFNx); IRO entries extracted on first
  use to files/modcache and reused while the archive is unchanged.
- Profile: files/mods/profile.xml (<Profile Language="en"><Mod Path="x.iro"><Option
  ID=".." Value=".."/></Mod>...</Profile>), loaded at boot; no profile = no mods.
- tools/test_mods.sh: 37/37 on the PC (generated IRO + folder mod). tools/fetch_deps.sh.
- Not yet: RuntimeVar conditions (game-memory checks; such folders apply unconditionally
  for now and are reported), hext from mods, FFNxConfig from mods into FFNx.toml (the
  launcher's job), directory listings of modded folders, and a test with real 7th Heaven
  mods on the Thor (the M4 exit test: IFRIT + Ninostyle Chibi).

## 2026-11-07 (M4: launcher)
- LauncherActivity is the app's entry point: Mods (list from files/mods in priority order,
  on/off, move up/down, per-mod options from mod.xml, add .iro archives or mod folders via
  the Android file picker), Settings (frame-rate mode 0-4, FPS counter), Game files (import
  from the Steam folder via the folder picker: ff7/resources/ff7_1.02/ff7_en -> ff7_en.exe,
  ff7/workingdir/data -> data, other languages skipped), Play. Pad-driven: D-pad focus,
  A confirms, B back, Start plays.
- libff7launcher.so: mod.xml/IRO metadata through the same src/mods code (JSON over JNI).
- Play: writes files/mods/profile.xml (all mods, Enabled flags), installs FFNx's runtime
  files from the APK (assets/ffnx, staged by tools/stage_apk_assets.sh) once per app
  version, writes FFNx.toml from FFNx's defaults + Android settings + the frame-rate choice +
  enabled mods' FFNxConfig, then starts GameActivity in its own ":game" process; when the
  game ends the process exits and the launcher shows again.
- Not run yet (the Thor was disconnected): first device run of the launcher is next.

## 2026-11-07: 120 FPS battles assessed; widescreen setting; mod run-time conditions
- Mod run-time conditions: src/mods/runtimevar.* evaluates 7th Heaven's RuntimeVar
  conditions (Byte/Short/Int with mask, Sys, counters, random) through a memory reader, with
  7thHeaven.var aliases installed next to the profile. Conditional folders apply only while
  their condition holds. tests/mods: 49/49.
- Widescreen: the launcher's Settings page gets an aspect choice (4:3, or 16:9 with uncrop,
  the default). writeFfnxToml sets aspect_ratio/enable_uncrop. refresh_manifests.sh collects
  each frame-rate mode with aspect 0 and 2 (ffnx_manifest_l{n}[_ar2].json). Needs the Thor to
  collect the widescreen manifests and re-lift.
- 120 FPS battles: not feasible as constant patches. See ROADMAP M5b; mode 4 keeps battles at 60.
- 120 FPS battles implemented (ROADMAP M5b): battle multiplier 8 in mode 4, with per-frame
  code stepping for the inexact steps (patch_recomp.cpp step_fraction/step_alternate, manifest
  "code_variants" lifted by run_lift.py). Refactored run_lift's manifest handling gives the
  same 384 variants at 240 sites on the existing manifests. APK builds. Needs the mode-4
  manifest from the Thor, a re-lift and a side-by-side check against 60 FPS.

## 2026-11-07: hext patches from mods
- src/mods/hext.cpp mirrors AppWrapper/HexPatch.cs (title line skipped, comments, +/- offset,
  addr=bytes with fill and pointer reads, addr:len, Delay). mods.cpp ff7_mods_hext lists
  each enabled mod's hext files in Wrap.cs order (lowest priority first; names from root,
  active Conditionals, active ModFolders; each name from Conditionals, ModFolders, root).
- src/host/ff7_hext.cpp applies them at boot (after the image is mapped, before FFNx) and
  checks each code write against recomp_variants.c (new run_lift output, weak until the
  next lift).
- tools/hext_manifest.sh: the code writes of given mods/profiles as re-lift manifests,
  read through the same src/mods code. A test mod patching 0x41BDE5 gives one more lifted
  variant (384 -> 385). tests/mods: 68/68.

## 2026-11-07: x86 interpreter for hext code patches
- src/interp/x86_interp.c: every instruction form in ff7_en (148 mnemonics, integer +
  string + x87; no MMX/SSE in the exe) plus pushad/popad, cmovcc, xadd, cmpxchg, bswap,
  bsf/bsr. Runs on g_eax.., the lazy flags (in: recomp_eflags, out: FK_EFLAGS), g_st and
  g_fpu_cw. A marked function is an entry override (target 0xFFFFFFFE in
  ff7_overrides.c); calls go to lifted code (call-site hooks and overrides honoured) or
  recurse into the interpreter for marked / never-lifted targets; ret ends the activation.
  Where the lift deliberately differs from hardware (div by zero -> 0, fdivp by 0.0 keeps
  the dividend, its pow/log formulas) the interpreter follows the lift, so a function
  behaves the same whether a mod made it interpreted or not.
- ff7_hext.cpp marks the function of every code write without a lifted variant (all of them
  until the next lift emits recomp_variants.c).
- tools/interp_difftest.sh: straight-line runs from the catalog, lifted by lift32 and run
  both ways from random states (exe mapped at its VAs, write-watch on all pages), plus
  control-flow tests. 6000 runs x 4 states: 17070 agree, 0 differ (6926 both fault on
  random pointers); control flow pass.
- Found in the lift along the way:
  - 8/16-bit sar shifted zero-extended values (`sar cx, 1` on a negative short gave a
    large positive one; game code e.g. 0x5A5368). Fixed: patches/pcrecomp/0018. Takes
    effect at the next lift.
  - fdivp/fdivrp st(0) (DE F8 / DE F0, CRT code at 0x7B3A30 / 0x7B3A3C) lifted as the
    st(1) form; the real instruction pops its own result away (checked natively on the PC).
    Fixed for all six pop-forms: patches/pcrecomp/0019. Takes effect at the next lift; the
    difftest now includes those runs (17032 agree, 0 differ).
  - documented approximations the difftest masks: CF after inc/dec, OF/PF of shifts,
    imul/mul flags, bt ZF, narrow cmps/sbb SF/OF, fcom kept in the integer flags.

## 2026-11-07: re-lift on the PC; hext status in the launcher
- Re-lifted with the manifests on hand (l1..l4): 25257 functions, 0 failures, patches
  0018 (narrow sar) and 0019 (fOPp st(0)) now in the APK, recomp_variants.c (384
  variants) emitted. The widescreen and mode-4 stepped manifests still need the Thor
  (refresh_manifests.sh).
- Two build fixes: the generated-sources glob is CONFIGURE_DEPENDS (a new generated file
  was not compiled until CMake re-ran), and ff7_hext.cpp references the variant table
  strongly -- a weak reference never pulls a member out of the static ff7_core archive, so
  the table was silently missing. CMake now stops if generated/ predates the table.
- ff7_hext.cpp writes mods/hext_status.txt (one row per hext file: state, data writes,
  code lifted / interpreted / without effect); the launcher shows a line per mod from it
  ("2 hext patches: 3 data, 1 code interpreted (last run)"), flagged when a file stopped
  early or a code patch had no effect.

## 2026-11-07: on the Thor -- speed, 120 FPS battles, quick start
- 60 FPS cap gone: the opening field runs at 119 FPS with vsync (fps_probe.sh).
- "The game looks sped up": the APK was lifted from manifests that predate the 120 FPS battle
  work and widescreen, and patched code with no lifted variant runs the ORIGINAL 15/30 FPS
  instructions. refresh_manifests.sh (modes 1-4 x aspect 0/2): 578 variants at 275 sites
  (was 384 at 240). tools/speed_probe.sh times the scripted opening scene: 16.4 / 16.1 /
  16.2 s at 30 / 60 / 120 FPS -- field speed is right in every mode.
- Safety net (patch_recomp.cpp): each FFNx code write is checked against the lift's variant
  table (ff7_code_runnable in ff7_overrides.c); a function whose patched bytes the lift
  cannot run is switched to the x86 interpreter instead of silently running the original
  code. 0 fallbacks after the refresh. FF7_INTERP_FALLBACK=0 turns it off.
- Two 120 FPS battle bugs of mine, found on the device:
  - the battle-enter countdown's step_alternate wrote the ModRM byte (+0x1B) instead of the
    imm8 (+0x1C) of `sub cl, 1`: `add byte [eax], 1`, a crash as the battle opened.
  - stepping the battle menu loop count to 0/1 left every other frame without the battle
    windows (the loop's last pass draws them). x8 keeps one pass per frame, as at 60.
- Open: ATB fills in 6.5 / 5.8 / 13.4 s at 30 / 60 / 120 FPS (tools/battle_speed_probe.sh):
  120 FPS battles run ~2.3x slow.
- Quick start (src/ffnx_port/quickboot.cpp; launcher Settings > Start; files/quickboot.txt
  or FF7_QUICKBOOT): skips the credits, picks New Game (or Continue, falling back to New
  Game without saves) and skips the opening FMV, driven off the game's mode; in the field
  7.2 s after launch. The title cursor (0x00DD6F24: 0 New Game, 1 Continue) was found
  with FF7_MEMDIFF=1, a watchdog-thread diff of .data/.bss. Continue with a real save is
  not tested yet (no saves on the device).
- Snapshot save states: not yet. FFNx keeps C++ objects with host pointers (gl_texture_set's
  std::maps, GPU texture handles) inside guest memory, so a memory image cannot simply be
  restored; see ROADMAP M5.
- Battle speed, measured as a full ATB refill after Cloud's first attack (the first gauge starts
  part-full from a seed that depends on the field frames, so it misleads): original 6.3 s;
  before the fix 60 FPS 3.1 s (2x fast: FFNx's truncated divides plus my zero clamp). Per-frame
  stepping now applies at every raised frame rate: 30 / 60 / 120 FPS = 5.7 / 6.2 / 6.2 s.
  x8 battles 13.8 s: opt-in (FF7_BATTLE120=1) until that is found.
- Test scripts default to 16:9 (deploy_ffnx.sh); the probes ask for 4:3 where they read pixels.

## 2026-11-08: save states (docs/SAVESTATES.md)
- Safe point: common_flip (ff7_core_game_loop is not the per-frame path on this build). The
  state records the host stack depth (from the thread's stack top) and the guest esp; loads
  wait up to 10 s for a frame where both match (early in the credits a nested loop flips).
- Cross-launch: FFNx's gl_texture_set lives in guest memory with std::map members (host
  nodes): restoring it as-is crashed on 0xbe00000001. Texture sets are now registered and
  rebuilt after a load (fresh maps, every loaded palette uploaded again). The heap layout is
  close to identical across launches (21 vs 20-21 free ranges) but not exactly; nothing relies
  on it.
- Cross-mode: FFNx's field caches/widescreen (ff7/field/enter.h) and the music are put back by
  the saved mode (FFNx's cached mode only updates next frame). Credits -> field load: field,
  16:9 layout, music 95 -> 2.
- Measured on the Thor: 26-30 MB per state, 3 MB on disk, saved in 0.1 s; resume at launch
  lands in the saved moment ~1.5 s after start.

## 2026-11-08: 120 FPS battles (x8) -- animation speed and ATB
- The user saw "character models shaking fast" in 120 FPS battles. A 118 FPS screen recording
  (adb screenrecord; frames via imageio-ffmpeg) showed Cloud's idle pose changing every frame.
  The keyframe counter in battle_update_3d_model_data (+0x13E / +0x316 imm8) advanced once per
  frame, twice the 60 FPS rate. It now steps 1 / 0 on alternate frames.
- ATB: FF7_MEMDIFF=2 (rising 16-bit words) found the actor gauges (0x9A8B14, stride 0x44).
  At x8 they filled twice as fast (party and enemies, about 22 000 / s). The battle menu step
  runs once per 120 FPS frame. The ATB tick at 0x4322AE now adds the speed on alternate frames.
  Refill: x4 6.0 s, x8 6.1 s (FF7_WATCH timeline). The probe's "x8 ATB 13.8 s" was a pixel
  misread of the pulsing full bar.
- Save states crash when loaded under other FFNx settings (a 60 FPS 16:9 state loaded at 120 FPS
  4:3 faulted at 0x660626). States now record the settings (R_CONFIG, format version 3), and a load
  under others is refused with a note. Older states are refused too.

## 2026-11-08: field animations at 60 / 120 FPS
- The user reported characters running too fast in the field above 30 FPS. FFNx's field code
  assumes animation files with common_frame_multiplier times the original frames: CANIM/CANMX
  frame numbers are scaled by it, and PC players install 60 FPS animation mods. With the game's
  own char.lgp animations, every walk and run cycle played 2x (60) or 4x (120) fast. Movement
  speed and scripted timing were right, which is why speed_probe.sh had passed.
- Fix (tools/ffnx_edit_android.py, ff7/loaders.cpp): field_load_animation's call to
  load_animation (+0x16D) goes through field_load_animation_smooth. At m = 2 / 4 it rebuilds
  the animation with n * m frames: original frame k becomes frame k * m, with interpolated poses
  in between (angles the shortest way round), and the last frame is held.
- Checked with FF7_WATCH (now also `*ADDR+OFF`: a field the game points to). Opening-scene model
  1 (field_event_data at *0xCC0B60, stride 0x88: currentFrame +0x68 in 1/16 frames, lastFrame
  +0x6A): 40 / 80 / 160 frames at 30 / 60 / 120 FPS, advancing 30 / 60 / 120 frames a second.
  The cycle takes 1.33 s in every mode.
- Not done: the world map (its models use other loaders; FFNx scales its frame intervals
  itself; no save that reaches it yet). A 60 FPS animation mod installed on top would be
  doubled again.

## 2026-11-08: battle animations at raised frame rates; 2x speed
- Battle models moved 4x fast at 60 / 120 FPS. The original 15 FPS battle advances a model's
  keyframe counter (battle_update_3d_model_data, model state +0xB9C) about 15 times a second;
  FFNx makes that 60 (+2 at 30 FPS, +1 at 60) or 120 at x8. Like the field, it assumes
  animation files with 4x (8x) the frames.
- Fix: each battle animation gets in-between frames the first time it is updated or drawn.
  The hooks are the nine calls of battle_update_3d_model_data and the four battle-model calls of
  draw_3d_model (0x5E0D3C / 0x5E0DDE), so weapon animations are covered too: they live in the
  same model's array at the body's index + 0x34. The factor is 4 at x2 / x4 and 8 at x8, and the
  x8 +1/+0 keyframe alternation is gone. ffnx_smooth_animation is shared with the field, marks
  what it has done (anim_header.rotation_order[3] = 0xA5), and only takes load_animation's
  layout. Weapon animations have no bones, only a root transform per frame.
- Measured (FF7_WATCH on Cloud's counter): original 20 frames at 13 / s; 60 FPS 80 frames at
  57 / s; x8 160 frames at 113 / s. That is the original pace in every mode. A recording at x8
  shows the sword and the soldiers' guns in every frame.
- 2x speed (launcher Settings, "2x speed (turbo)"): FFNx's speedhack starts at 2x
  (speedhack_min = 2.0). With 60 or 120 FPS chosen, the game uses its 60 FPS timing
  (ff7_fps_limiter 3), which at 2x is shown at 120 FPS. In game, L3 then L2/R2 toggles it
  (FFNx's shortcut). Checked: 118 FPS shown, and opening-scene animations advance at twice the
  60 FPS rate.

## 2026-11-08: field camera stuck in md1_1 ("freeze" after the station)
- Report: after the station, walking up in the next area froze the game. It had not frozen: the
  camera stayed put while Cloud walked off the visible part of md1_1 (field 117). Pressing down
  brought him back and the next step started a random battle.
- Cause: FFNx's smooth background scrolling projects the player with a float camera matrix
  (ff7/field/utils.h, engine_apply_matrix_product_float_66307D). It hands a local
  `float matrix[16]` to two game functions; through the guest bridge a `float *` is an
  out-parameter of one float, so the game wrote 64 bytes into a 4-byte guest block (heap
  overrun, every frame of a scrolling field) and the matrix came back uninitialized. The
  projected player was (0.1, 8037) instead of (170, -20), so the camera sat clamped at the
  field's bottom edge. Fix (tools/ffnx_edit_android.py): the matrix crosses as a 16-float struct.
  This is the only FFNx call that passes a float array to the game.
- Found with two save states of the frozen game: field id 0xCC15D0, the trigger header's camera
  range, the md1_1 walkmesh/camera from flevel.lgp (Cloud on triangle 70; the hand projection
  matched), then a one-off FFNx log of the raw and clipped camera point.
- Also: bgfx rebuilt the swapchain after every present. Android answers VK_SUBOPTIMAL_KHR to
  any swapchain whose preTransform is not the panel's rotation (bgfx asks IDENTITY; the Thor's
  panel is ROTATE_90 and the compositor rotates). patches/bgfx/0001: on Android SUBOPTIMAL is
  not a reason to rebuild; a size change still comes as OUT_OF_DATE.
- Note for later checks: /proc/uptime counts suspend time, SurfaceFlinger's --latency times
  do not; compare frame times with each other, not with uptime.

## 2026-11-08: scenery over text boxes (nmkin_1); float results across the guest bridge
- Report: in the reactor entrance (nmkin_1, field 120) the stairs, railing and pipes were drawn
  over every text box. All 400 layer-2 tiles had depth 0.0 (the nearest).
- Cause: FFNx rebuilds the baked layer-2 depths for fields whose near plane is over 50
  (ff7/field/field.cpp, field_initialize_background_depths) with the game's
  field_layer_sub_623C0F, called through the guest bridge. The bridge read a float result as
  `g_st[g_fp_top & 7]`, but in the lifted x87 model st(0) is always `g_st[0]` (g_fp_top only
  counts pushes): every float/double a game function returned to FFNx read as a stale slot,
  usually 0. FFNx's layer 3/4 depths came from the same call. The other direction was wrong too:
  a native function returning a float to the game wrote a slot instead of pushing.
  Fix (src/ffnx_bridge/guest_abi.h): results read g_st[0]; native float results use the lifted
  code's own fp_push_impl.
- Checked on the Thor: the depth function now returns 0.001 / 0.87 / 0.976 / 0.995 for ids
  1 / 100 / 500 / 2000; nmkin_1 reloaded has no zero-depth tile and Biggs's box is drawn whole.
  Fields without the rebuild (station, md1_1) had correct depths with or without the fix.
- Found on the way: finishing a battle after loading a state aborted ("free of a pointer outside
  the guest arena"). FFNx's button-prompt list (ff7/universal_buttons.cpp, prompt_resources)
  is host state pointing at game objects; after a load it still named the old session's
  objects and the menu reload freed whatever was there now. A third save-state hook
  ("ffnx-prompts") keeps the list in the state and renews the restored prompt texture sets'
  host parts (gl_set, atlas texture) after the texture rebuild. States saved before this have
  no record: the list is cleared, and their prompt objects keep stale host pointers (save again).
- Note: "quick" in tools/ss_cmd.sh and Select+L1/R1 mean the current numbered slot
  (savestates/current.txt), not quick.ff7s.

## 2026-11-08: bottom screen companion (M7 step 1)
- The Presentation on the Thor's second display now hosts CompanionView (Android Canvas), not a
  bgfx swap chain: crisp text, native touch, nothing added to the game's renderer.
- State: src/ffnx_port/companion.cpp builds a JSON snapshot on the game thread (from
  ffnx_recomp::step_code, every 100 ms) -- getmode() calls into the game, so the UI thread
  must not -- and the UI thread copies it (JNI CompanionView.nativeState).
  - party: savemap chars[party_members[i]]. max_hp/max_mp are the game's last stat
    calculation (menu/battle); a member who joined since (Barret: 318/222) falls back to
    base_hp/base_mp until then. The runtime party array (0xDBA498, 0x440 each) has the same
    lag.
  - battle: battle_context->actor_vars[0..2] (live HP/MP), ATB at 0x9A8B14 + 0x44*slot,
    enemies actor_vars[4..9] with enemyActorsMask; enemy names from the scene's type records
    at 0x9A8E9C (0xB8 each, FF7 text name first), indexed by actor_vars.index (1.02 US).
  - Checked against the game's own menu and battle window: identical numbers.
- Commands: a mailbox drained on the game thread: 2x speed (GameHacks::companionToggleSpeedhack,
  2x on / normal; FFNx's toggle turns the hack on at its current speed, 1x without the
  launcher's 2x option), save/load state (current slot). Menu = a 150 ms Triangle press
  injected into the pad.
- Testing taps: `adb shell input -d 4 tap X Y` (logical display 4 = bottom screen);
  screenshots: `adb exec-out screencap -p -d 4630946482288158084` (bottom) /
  `-d 4630946441858561667` (top).

## 2026-11-08: battle windows on the bottom screen (M7 step 2)
- In battle the game draws its windows as pre-transformed 2D quads in the band y 330..450 of its
  640x480 frame. gl_draw_indexed_primitive (FFNx edit) asks ffnx_companion_route_2d about each
  battle TLVERTEX draw; one entirely inside the band is submitted by Renderer::draw to view 250,
  whose frame buffer is the bottom screen's swap chain (bgfx window frame buffer on the
  Presentation's SurfaceView, D24S8 depth) and whose ortho projection puts x 0..640 / y 330..450
  across the top of that screen. The top screen no longer gets those draws, so the battle is
  uncovered; the action-name box, damage numbers and the target hand (above the band) stay.
- View 250 is set up in Renderer::show for the next frame (only in battle with a bottom
  screen); FFNx's own views stay 1..n.
- Bottom screen: a FrameLayout with the SurfaceView under CompanionView; in battle
  CompanionView leaves the band (width * 120/640 px) transparent and draws enemies and the
  touch deck below it.
- Cost: none measured (top screen 118 FPS in battle with both screens drawing).
- Not yet seen on the device: the Magic/Item lists (same band, so routed the same way); adb key
  presses are too slow to catch a command turn reliably.

## 2026-11-08: bottom screen battle layout and touch; Magic crash
- Layout (user request: enemies above, compact; bigger command window): CompanionView draws
  enemies in two compact columns at the top and the deck at the bottom, and tells native code
  the area between (ff7_companion_set_area). companion_render.cpp lays the game's windows out
  there: on a command turn the band's left part (x 0..267: name + command menu) and right part
  (267..640: HP/MP/Limit/Time) stacked at ~2.8x; when a window crosses x 267 (Magic/Item/Limit
  lists) the whole band (y 330..480) at full width, up to 1.5x taller than wide. Window frames
  and headers are batched across both parts, so each routed draw is submitted to every
  region's view (Renderer::draw, extra views first with BGFX_DISCARD_NONE) and each view's
  projection crops its part. The layout goes to CompanionView in the snapshot for touch.
- Touch: the game's hand cursor (a 48x26 quad, texture rect 0.75,0.0625-0.9375,0.164) is
  tracked each frame; a tap maps back to game 2D coordinates and the game thread presses the
  D-pad one step at a time (held 4 frames, 6 frames apart, at most 24 steps) until the hand is
  on the tapped row/column, then Circle. With no menu hand in the windows (choosing a target on
  the top screen) a tap confirms. In battle the deck's first button is Back (Cross).
  Checked on the Thor: Magic -> Bolt -> target, by touch; Bolt hit for 92.
- Magic crashed the game (found by the touch test): FFNx's magic_thread_start called the
  game's loader callback natively (a guest address: jump to 0x5AEC40). It is now a guest call
  (tools/ffnx_edit_android.py). Every first spell in a battle hit this.
- Loading a state and then casting crashed in gl_draw_sorted_deferred ("free of a corrupt or
  foreign guest block"): FFNx's two draw-queue arrays (gl/deferred.cpp) are allocated once
  from the game heap and kept in host globals, which a load does not restore. Hook
  "ffnx-deferred" saves the two pointers with the state and restores them (states without the
  record get new arrays).

## 2026-11-08: mod catalogs in the launcher (M4 step 6, "Get mods")
- Format from 7th Heaven's source (tsunamods-codes/7th-Heaven): default subscriptions
  iros://Url/https$github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/
  {qhimm,sega}.xml (104 + 9 mods); Catalog > Mods > Mod (ID GUID, Name, Author, Category,
  Description, Link = info page, Tags, Requirement/ModID, MetaVersion, LatestVersion with
  repeated Link = download alternatives, Version decimal, ReleaseDate, ReleaseNotes,
  PreviewImage, DownloadSize in KB). Catalogs refresh after a day; merged by ID (higher version).
  Updates: catalog Version > installed Version.
- Links: iros://Url/<scheme>$<rest> (raw spaces and brackets in paths), iros://GDrive/<id>
  (docs.google.com/uc?id=..&export=download, then the warning page's form or confirm/uuid
  fields; "Quota exceeded" page = error), iros://ExternalUrl (browser). Live: 77 Url, 41 GDrive.
  Files: 41 .7z, 34 .iro, 1 .zip among the Url links; Drive files sniffed.
- Launcher: ModCatalog.java (subscriptions, cache files/catalogs, parse, merge, search, the
  installed registry files/mods/catalog_installed.json), ModDownloader.java (resumable HTTP
  with its own redirects, free-space check, IRO/zip/7z by signature; Commons Compress + XZ
  for 7z), LauncherActivity "Get mods" page and mod pages, Mods page Update / Update all,
  Settings > Mod catalogs. A new install is enabled; an update keeps the library name (order
  and options stay). INTERNET permission added.
- Checked on the Thor: catalogs fetched (113 mods); Jessie Mod (.7z, mod.xml + folders) and
  Curse Ring Challenge (Google Drive -> .iro) installed, enabled, loaded by the game
  ("2 mod(s), 61 game paths replaced"), then removed from their pages.
- Fix: some catalog links are iros://Url/https://host/... (no `$`); they resolved to host
  "https" (Arranged Soundtrack, Cosmos mods, Chthonic Harmony). Both forms are read now.
- Download queue (DownloadQueue.java, one per process): catalog installs/updates queue up and
  run one at a time on a worker while the launcher stays usable (Play too). A Downloads page
  in the left menu shows each item (progress bar, sizes, %), reorders / cancels waiting ones,
  cancels the running one (its .part is deleted), retries failed ones, clears finished ones.
  Get mods rows and mod pages show "Queued" / "Downloading n%"; the status line shows the
  running item and how many wait. Waiting items persist in files/downloads/queue.txt and
  restart (the running download resumes from its .part) when the launcher opens again.
  Not yet exercised on the Thor (the user was playing).
- Mods that replace files inside LGP archives (NinoStyle: char/*.hrc ...) did nothing: the
  overlay watched only data/, mods/textures/ and the root. It now also watches 7th Heaven's
  ExtraFolders (ambient, direct, lighting, mesh, music, override, save, sfx, shaders, time,
  voice, widescreen); FFNx reads LGP entries from direct/<lgp>/<file>. Checked on the Thor:
  NinoStyle Cloud/Barret/NPC models load; Echo-S music/voice and Cosmo Memory FMV now open.
  The knocked-out MPs on the Sector 1 platform look the same with NinoStyle off (game pose).
- override/ redirection crashed at boot (kernel2.bin): FFNx lower-cases the path it built
  from basedir ("/storage/.../android/data/..."), and the game-root test was case-sensitive.
- vgmstream (streamfile_stdio.c) and SoLoud (soloud_file.cpp) fopen now go through the path
  mapping + overlay (force-included ffnx_file_paths.h): FFNx hands them game paths
  ("C:\FF7\data\movies\opening.ogg", "<basedir>/data\sound\audio.dat"), which failed.
- Battle: a confirm held past 200 ms auto-repeated (the game's repeatable query: 200 ms delay,
  50 ms interval), so a firm press on Attack also confirmed the target and the aiming hand
  vanished. In battle, non-direction buttons now count once per press (ffnx_edit_android.py,
  ff7_query_repeatable_input). FF7_INPUT_TRACE=1 logs the input state per frame in battle.
- Known: a save state taken during the battle swirl crashes (memcpy from null in an FFNx
  export); toml configs inside mods ("music/vgmstream/config.toml") still fail to parse
  (toml++ opens them with std::ifstream, not routed); the bottom screen shows "MP" instead of
  enemy names with Echo-S.
- Mod conflict checker (ConflictChecker.java; src/mods ff7_mods_conflicts_json, also in
  libff7launcher). Before a download (catalogs list no files): the same kind of replacement as
  an enabled mod (two field model packs, two soundtracks / FMV / voice packs, two gameplay
  overhauls, ...) from category, tags and name, and Forbid entries in installed mods' mod.xml
  -> a "Possible conflicts" dialog (Install anyway / Cancel); mod pages list them too. After a
  download: the profile loaded exactly as the game loads it, every game file two enabled mods
  both replace (winner = higher in the list), grouped by area, plus <Compatibility>
  Forbid/Require -> a summary on the Mods page, notes on each row, "All details". Checked on
  the Thor: Arranged Soundtrack vs Echo-S share 93 music/movie files, vs Cosmo Memory 2 movies;
  installing FFNx FF7Music warns about the Arranged Soundtrack. Unit test: 75 passed.
- Field: NinoStyle Cloud turned around for a frame or two every ~0.5 s while standing. Not the
  model: its idle animation (acfe.a, Y-X-Z order) spells the hip rotation two ways --
  (-89, -180, -180) and, for single keyframes, (269, 0, 0) -- the same orientation, so the game
  shows each keyframe fine, but our 60/120 FPS in-between frames blended per angle and swung the
  bone 180 degrees. The blend now takes the spelling nearer the previous frame (middle axis
  180 - v, the others v + 180), and angle differences use remainderf (fmodf of a difference
  below -540 was negative). Offline check on acfe.a: worst in-between deviation 2.0 -> 0.001;
  on the Thor 60 idle frames show no jump (max 1.9 vs 11.5 per flip). The smoothing block in
  ffnx_edit_android.py now holds the final code (an edit that rewrites another edit's output
  re-inserted it on the next run).
- Bug sweep: mods' config.toml (music/vgmstream, sfx, voice, ambient; FFNx widescreen/time/
  lighting configs too) never loaded -- toml::parse_file opens with std::ifstream, past the
  fopen macro. ffnx_prelude.h now routes toml::parse_file through hle_host_path (mapping +
  overlay); the log's "Parse error ... config.toml" warnings are gone. The bottom screen's "MP"
  enemy name is correct (the first fight's guards are MPs). Running right at the Sector 1
  station puts Cloud on the train's side steps out of sight with or without mods: the game's
  own walkmesh. The swirl crash: saves are refused during the swirl ("between scenes"), and
  ten swirls with saves requested every 0.1 s did not crash; the one crash had no save in its
  log, so it is an intermittent swirl crash, not reproduced since.
- Boot crash after installing Finishing Touch: its "UI Theme" option (on by default) says
  "Enhanced Stock UI mod required". Theme/Hext/00-Spacing.txt detours 0x7217C5 to 0x914000,
  whose first 16 bytes (the moved mov/imul) that other mod supplies; without it the jump lands
  on zeros (add [eax], al with eax = 7) at the New Game screen -- 7th Heaven would crash the
  same way. Found with a new crash report section: the x86 interpreter's last 48 steps and the
  code bytes at the last two (src/interp/x86_interp.c ff7_interp_dump). The launcher now warns
  on the Mods page when an option that is on names a catalog mod as required that is not
  enabled (ConflictChecker.optionNeeds). The user's profile has Theme = 0 (boots again).
- M8 game boosters (src/ffnx_port/boosters.cpp, BoosterIcons.java): speed 1x/2x/3x (FFNx's
  speed hack), random battles off (FFNx's battle_wanted), battle enhancement (ours: party HP/MP
  full in battle -- actor_vars plus the two copies the game draws from, 0xDBA498 + 0x440 * slot
  and the ATB-side records at 0x9A8B14 + 0x44 * slot -- and the Limit gauge byte at +0x1B of the
  0xDBA498 record, the savemap's limit bar outside battle). Set from the bottom-screen deck
  (Speed / Battles / Battle+), FFNx's L3 shortcut mode (Cross = battle enhancement) and the
  launcher's Settings (files/boosters.txt, read at the first frame). Top-right icons are an
  Android view fed by the companion snapshot. Above the display's 120 Hz the speed hack needs
  vsync off; bgfx's Vulkan backend then wanted IMMEDIATE, which Adreno lacks, and fell back to
  FIFO (capped at 120): patches/bgfx/0002 falls back to MAILBOX. Checked on the Thor: battle at
  1x 60 FPS, 2x 119, 3x 178 cycling from the deck; HP stays 302/302 under the guards' fire.
- Bottom screen in battle (launcher Settings): Automatic / enlarged split / the strip as drawn /
  off (files/companion.txt). Automatic shows the strip as drawn when a User Interface mod is on.
- Squeezed dialogue text with Finishing Touch + Enhanced Stock UI: load order, not the port.
  Echo-S ships its own menu fonts (Echo-S/menu/usfont_*) and was above the two UI mods, so its
  font won while their hext still set the letter widths (0x99DDA8) for theirs. With the UI mods
  first, the text is right. The launcher now puts a newly added User Interface mod above the
  content mods, and the conflict summary flags a content mod whose menu textures hide a UI
  mod's, with a "Put interface mods first" button. The option-needs check now ignores
  sentences that name a mod as one choice of several ("Requires either ... or New Threat 2.0").
- Enhanced Stock UI froze the Echo-S intro at its second message (6 lines in a 5-line box):
  OK did nothing. Its Field patch moves the box height the paging code compares against to
  0x91C94A (137) and shrinks the drawn one (104); the wait-for-OK state (mode 4) needs
  line_row == (height - 9) / 16 + scrolls - 1, but text drawing stopped at row 4, from the
  old height. The draw check at 0x631B31 is patched too, yet the hext loader switched only
  "the function at or below" it (0x631AA7) to the interpreter -- and 0x631AA7 is a label inside
  0x631945, whose lifted body has its own inline copy of that code, so the patch never ran.
  tools/gen_extents.py now lists the guest ranges every lifted function covers
  (generated/recomp/recomp_extents.c, also written by run_lift.py), and a hext or FFNx code
  write with no lifted variant switches every function holding the bytes (here 17). The intro
  now pages through; any earlier mod patch that landed in inline-copied code benefits too.
- Still open with Finishing Touch + Enhanced Stock UI in battle: the party window draws the
  name under the HP numbers (same on the top screen, so the game's layout with these options,
  not the bottom-screen crop); "ME" at the left edge. To compare with Windows 7th Heaven.
- Battle windows stay on the top screen (user decision 2026-11-08: the bottom-screen views looked
  cluttered, more so with UI mods). The launcher setting is gone and Play writes
  battlewindows=off; companion_render.cpp also defaults to off without companion.txt. The split
  and whole-strip views remain in the code (companion.txt "split" / "whole") for testing. In
  battle the bottom screen shows the enemy gauges and the deck.
- Battle windows "jumbled" with Finishing Touch's UI Theme on (+ Enhanced Stock UI): the name is
  drawn under the HP numbers and a header sits off the left edge. Without the Theme (theme = 0,
  with FT's "Theme off" variants icons/fieldicons/dialogue = 2) both battle windows and field text
  are clean, so the user's profile uses that. Whether the Theme layout is a port bug or the mod
  as on Windows is not settled (needs a Windows 7th Heaven comparison).
- "Dark field" late in a session: Echo-S's Day Night option (on by default) drives FFNx's
  time-of-day lighting from its in-game clock; the same field at the start of the game looks the
  same with it on or off.
- Performance pass for heat and smaller devices (2026-11-08). Baseline, Sector 1 platform at 2x
  speed with the user's mods: GPU 79 % busy at 550 MHz, the game process 93 % of a core, ~57 C.
  Found and fixed:
  - FFNxConfig conditions were ignored: 7th Heaven applies <key opt="v">value</key> only while
    option opt is v. Enhanced Stock UI's internal_resolution_scale = 4 (option off by default)
    and Echo-S's enable_time_cycle (Day Night off) applied anyway. modinfo keeps the attributes,
    the launcher checks them (ModLibrary.Mod.optionsMatch).
  - Render scale: mods ask for 4x (3416x1920 for a 1080p screen). Launcher Settings >
    Performance: Balanced (default) caps it at the smallest multiple covering the screen (3 on
    the Thor, 2 on 720p), Cooler one less, Best quality leaves the mods' value. GPU load at
    scale 4 / 3 / 2: 79 % @550 / 77 % @401 / 49 % @401 MHz.
  - Frame skipping when sped up (Balanced/Cooler): at 2x/3x only every 2nd/3rd frame is drawn and
    presented (boosters.cpp ffnx_frame_skip_next, renderer.cpp edits: a skipped frame's draws are
    discarded, nothing presented; never during movies). The FPS counter counts game frames, so
    it still reads 120 at 2x. Vsync stays on (only the 1x rate is presented).
  - FFNx's frame limiter spun on QueryPerformanceCounter for the whole wait; it now sleeps until
    0.25 ms before the frame (misc.cpp edit). simpleperf: clock_gettime was 16 % of samples.
  - bgfx's Vulkan descriptor pool chunk was 10240 sets (FFNx's setting); Adreno's
    vkResetDescriptorPool memsets the whole pool every frame -- 23 % of all samples, on the
    render thread. Now 1024-set chunks (bgfx adds chunks when a frame needs more).
  - ffnx_edit_android.py did not apply to a fresh tree (ffnx_prepare.sh): some edits match the
    text rewrites' output, others the input. main() now runs edit passes and rewrites until all
    match; a re-run applies nothing.
  Profiling: run-as com.ff7recomp simpleperf record -p <pid of com.ff7recomp:game> -e task-clock
  --call-graph fp; symbols with the NDK's binary_cache_builder.py -lib <cxx obj dir>.
- M6 step 1: achievements offline. PS1 savemap base 0x9C6E4 (PS1 cheat codes put gil at
  0x9D260; FFNx's savemap struct has gil at +0xB7C; the PHS/save flag code 0x9D2A6 lands in the
  field banks, as expected). Characters at +0x54, 0x84 each (Cloud: level 0x9C739, kills 16-bit
  0x9C75C, Limit uses 0x9C75E, exp 0x9C774), play time 0x9D264. rcheevos' rc_runtime (not
  rc_client: no server, no login) with the RA local-achievements file format, so a set can be
  written with RA's own tools. Achievements are evaluated only in gameplay modes; entering play
  from the title screen and loading a save state reset the runtime. The official RA set cannot
  be fetched without their API: the starter set is ours. RA's local format: after the
  description come progress, max, format, then author and points (four colons, not five).
- M6 story and boss achievements: 22 more, on the Game Moment (story progress; field bank 1
  word 0 = savemap +0xBA4 = PS1 0x9D288; watched on the Thor: 1, 2, 6 through the opening).
  Values from the FF7 speedrun community's Game Moment sheet (linked from ff7speedruns.com
  "Game Moment"): Guard Scorpion 27, reactor 33, Air Buster 140, Wall Market 188, Aps 209, plate
  236, Shinra HQ 260, Rufus 320, left Midgar 341, Kalm done 385, Bottomswell 388, Dyne 463,
  Gi Nattak 514, Temple 604, Demons Gate 630, Jenova LIFE 673, end of disc 1 677, Diamond Weapon
  1570, Proud Clod 1603, Hojo 1604, end of disc 2 1620, bottom of the crater 1999. Each unlocks
  when the moment crosses its value. The sheet has some values far out of order (disc 2
  flashbacks and revisits in the 1100-1400s), so a late one could fire early if the moment
  passes its value during one of those; to be checked by players. The built-in set is now
  rewritten at each start (ff7-local.txt); players' own additions go in ff7-custom.txt.
  Checked on the Thor: a custom achievement on the moment crossing 2 unlocked after the first
  battle; all 33 conditions parse.
- 2026-11-09 ChaOS (.7z, 7-Zip Ultra: 256 MB LZMA2 dictionary) crashed the launcher at every
  start: commons-compress/xz allocate the window as one Java array (OOM at the 256 MB growth
  limit) on the download queue's thread, and the queue resumes the item at each launch.
  android:largeHeap is NOT a fix: ART's main space then spans 0x12C00000-0x52C00000, over the
  game's guest arena at 0x33000000 (":game" exits with 70, "cannot reserve"). Capping the xz
  window does not work either (LZDecoder.reset writes buf[dictSize-1]). Now .7z is unpacked in
  native code (src/android/un7z.c, LZMA SDK 24.09 7z reader in libff7launcher): each solid block
  is decoded into a memory-mapped file; a block that is one file (an .iro) is renamed into place.
  ChaOS.iro unpacks byte-identical; a multi-entry test archive too. commons-compress and xz are
  gone from the app. The download queue now fails an item on any Throwable, and logs failures
  (tag FF7Mods).
- 2026-11-09 Launcher restyle, FF7-inspired (original drawing, no game assets): blue gradient
  windows with a light double border (window() in LauncherActivity), white text with a hard
  drop shadow, cyan labels; the left menu is a command window (Play first) with a pointing-glove
  cursor (HandCursor.java: full on the focused item, faint on the page on screen); the status is
  a one-line info bar above the page; dialogs, checkboxes, radios and fields themed (theme(),
  ff()). Fixed on the way: ModLibrary.load() emptied and refilled the list the background
  conflict check iterates (ConcurrentModificationException at launch); the list is now built
  aside and published whole, copy-on-write.
- 2026-11-09 Pad: A confirms, B cancels (GameActivity.xinputBit). FF7 uses the Japanese layout
  (OK = Circle = XInput B 0x2000, Cancel = Cross = XInput A 0x1000), so Android's A now sends
  0x2000 and B 0x1000. Everything downstream works on the bits (quickboot, the bottom-screen
  deck), so only the launcher's L3-shortcut hint changed (A random battles, B battle+).
  Checked on the Thor: main menu, A opens Item, B backs out.
- 2026-11-09 Get mods: header (count, Refresh, Update all), one search field, categories with
  counts in a left column, rows that open the mod page with one action button. Left menu
  narrowed to 214dp.
- 2026-11-09 Bottom screen dims during cutscenes: companion snapshot "cine" = a movie playing
  (movie_object->is_playing) or, in the field, the UC flag (opcode 0x33, handler 0x614155:
  field global +0x32, mirrored at 0xCC040C, non-zero = the script holds the player's control).
  CompanionView fades a black layer to 85% over 1.2 s (out 0.7 s) on an ease-in-out curve,
  after the state holds 250 / 400 ms (no flicker from one-frame UC toggles). Checked on the
  Thor: Echo-S's intro scene dims, control at Sector 1 Station lights it again.
- 2026-11-09 Movie mods: [Tsunamods] SYW Unified FMV 1.04 (4.0 GB .iro, AI upscaled and
  interpolated to 30 fps) installs from Get mods and plays: the opening movie holds 30 FPS on the
  Thor. Movies decode on the CPU (our FFmpeg has no MediaCodec): one thread took 1.1 cores and
  the CPU sensor climbed 60 -> 70 C in 30 s. With 3 frame threads (ffnx_edit_android.py,
  video/movies.cpp) it is about 1.3 cores in all and levels at 60-63 C. The catalogs have no
  60 fps movie pack. Hardware decoding (MediaCodec) would be the next step if lesser devices
  cannot keep up.
- 2026-11-09 Heat, round 2 (field, 120 FPS, ChaOS + Echo-S): GPU 71% busy at 401 MHz, game
  process 42% of a core. (1) Balanced render scale rounds to the nearest 640x480 multiple, not
  up: 2 on the Thor (1706x960 for a 1080p screen) instead of 3 (2560x1440, 1.8x the pixels shown):
  GPU 71% -> 46%, no visible loss on the 6" screen. (2) FFNx recomputed every model's normals on
  the CPU per draw for per-vertex game lighting (gl_calculate_normals + vector helpers ~7.6% of
  the process); now cached per vertex/index buffer with a 3-lane fingerprint of the positions
  (ffnx_edit_android.py, gl/gl.cpp): under 1%. (3) show_version / show_renderer_backend off (the
  FPS line stays the launcher's choice). Left as is: sub_006465FB (field background tile walk,
  10%: lifted game code at -O1), the Adreno vkResetDescriptorPool memset (6%, pool 1024 sets),
  bgfx vertex copies (~7%), Android's own swapchain clock_gettime.
- 2026-11-09 15-minute soak after round 2 (Reactor 1 field, 120 FPS, 1x, Balanced = scale 2,
  ChaOS + Echo-S + 6 more mods), from a 47 C baseline: game process 41% of a core and GPU 46% at
  401 MHz every minute; big-core sensors level at 56-58 C (spikes to 61), GPU 50-54 C, flat from
  minute 3 on. The Thor exposes no fan cooling device in sysfs, so fan speed is not measured.
- 2026-11-09 Build from a fresh clone (tools/build_all.sh, run in ../FF7Clean): passes end to end,
  APK boots into the field with mods on the Thor; libff7.so matches the dev build (128 bytes
  apart). What a fresh clone lacked, now fixed: (1) patches checked out CRLF under Git for
  Windows' core.autocrlf=true (bgfx patches failed): .gitattributes keeps *.patch / *.sh LF;
  (2) 16 of FFNx's libraries in external/deps had been cloned by hand (CMake failed on cmrc),
  and openpsf carried an unrecorded edit: fetch_deps.sh pins them by commit,
  patches/openpsf holds the edit; (3) the FFNx code-patch manifests were only in analysis/
  (collected on a device): they hold FFNx's own patch bytes and addresses, no game bytes, so
  they are committed in config/ffnx_manifests; (4) machine paths in tools/*.sh: tools/env.sh
  finds the SDK/NDK/JDK/LLVM/MSBuild. The catalog a fresh clone builds is byte-identical.
- 2026-11-09 The game is built on the device; the APK carries no game code. Launcher: Game files
  > Find my FF7 folder (SAF) imports the Steam folder, then BuildService (foreground, wake lock,
  progress notification) runs GameBuild: check ff7_en's SHA-1 (1.02 US), unpack assets/kit.zip
  into files/kit, lift with python.org's Python 3.14 for Android (libpyrun.so + libpython3.14.so,
  capstone 5.0.7 built for Android, pefile), compile with clang 20.1.8 built for Android (one
  llvm-driver binary, libllvm.so, run as `libllvm.so clang` / `libllvm.so ld.lld`), and link
  with the runtime's archives (android/kit, FF7_NO_GUEST) exactly as the PC links libff7.so: the
  kit's link.args is clang++ -### of the PC link, paths mapped (tools/make_device_kit.py).
  GameActivity System.load()s files/game/libff7.so (or a bundled one: gradle -PbundleGame=ON).
  config/catalog.json.gz (addresses only) is committed; the device lift is byte-identical to the
  PC's. APK 74 MB (clean build). First Thor build: 582 s (lift 3.4 min on one core, compile
  6 min, 5 at a time, link 1 s).
- 2026-11-09 Faster and cooler device build. (1) run_lift.py --chunk-bytes 4000000: files by size,
  not 200 functions (one held 58 MB of C and set the compile's floor); --shard I/N lifts every
  Nth function (verified: all 25257 bodies and every table identical to the unsharded lift).
  (2) Pipeline: each C file is compiled as soon as it is written; one lift process is enough (it
  writes C several times faster than 4 compiles use it; each extra shard repeats ~35 s of setup).
  (3) Cores and heat, measured (compiles finished in 90 s, average CPU sensor after 90 s): 2 on
  0-6 16/71 C, 4 on 0-6 30/84 C, 6 on 0-6 33/88 C, 4 on the four 2.8 GHz cores 30/77 C. The
  efficiency cores add little but heat, the prime core the least work per watt: builds run on
  the middle cluster (taskset), nice 10, 4 at once, fewer if the average CPU sensor passes 86 C
  (the Thor's thermal HAL reports no headroom; the hottest single sensor spikes to 90+ under any
  full load, so the average decides). "Quiet build": 2 at once. (4) The device clang is built
  with PGO (tools/train_device_clang.sh: an instrumented build compiling a sample of the lift on
  the Thor; config/clang-device.profdata.gz, clang's own counts only) and ThinLTO: 9.55 s -> 7.07 s
  per 4 MB file on a 2.8 GHz core, same objects. (5) Binaries the APK carries had the build PC's
  paths (clang's version string named the repository and its revision; __FILE__ in the runtime's
  archives): LLVM_APPEND_VC_REV=OFF, and -ffile-prefix-map (tools/env.sh FF7_PREFIX_MAP) in the
  clang, kit, FFmpeg, capstone and launcher builds; FFmpeg's compiled-in configure line
  (avcodec_configuration()) is replaced after configure. The APK has no build-PC paths left.
  Result on the Thor: 486 s at an average CPU sensor of ~80 C (was 582 s, unmanaged), boots into
  the field at 119 FPS. APK 67.7 MB.
- 2026-11-09 Quiet build on the Thor: 827 s at an average CPU sensor of 66-70 C (default 486 s
  at ~80 C).
- 2026-11-09 FF7's menu sounds in the launcher (Sfx.java), decoded on the device from the
  player's data/sound/audio.fmt + audio.dat (nothing of the game in the APK) into cached WAVs,
  played with a SoundPool. audio.fmt: per ID from 1, length, offset, loop (16 bytes), then a
  WAVEFORMATEX and its cbSize extra (MS-ADPCM coefficients); an empty slot is 42 bytes with no
  extra (750 entries, all MS-ADPCM 44.1 kHz). The decode matches an independent Python decoder
  sample for sample. IDs from the game's own menu with FFNx trace_sfx: 1 cursor and confirm,
  3 invalid (buzzer), 4 cancel. Clicks play 1 through an accessibility delegate theme() sets on
  every clickable view (Android calls it on each performClick even with accessibility off),
  D-pad focus moves 1, B/Back 4, failure messages 3. Settings > Menu sounds turns them off.
- 2026-11-09 Launcher sounds = what the game plays. The title screen's NEW GAME / Continue and
  the menu both play sound 1 for moving and selecting (FFNx trace_sfx). But with mods FFNx plays
  external sounds first: sfx/config.toml maps a game ID to another file (Cosmo Memory's
  UI_Dissidia option: 1 -> 6161.ogg, 3 -> 6121.ogg, 4 -> 6439.ogg), so the game's select sound
  was the mod's while the launcher played audio.dat's. Sfx.java now resolves like FFNx:
  config.toml's first shuffle/sequential entry, then sfx/<id>.ogg, through the enabled mods
  (Sfx.nativeModFiles: ff7_mods_load + ff7_mods_redirect, IRO entries extracted to
  cache/modfiles; one lock with the conflict report, which loads the same global overlay),
  audio.dat only without a mod sound. Re-resolved when profile.xml changes.
- 2026-11-09 The device link crashed (ld.lld: "Pointer tag ... was truncated", a free of a
  pointer whose heap tag was gone) on a rebuild, then every time for those inputs; earlier builds
  had linked. Single-threaded (--threads=1) it links in 0.76 s to the same libff7.so (byte for
  byte). GameBuild links with --threads=1.
- 2026-11-09 Updates in the launcher (Updater.java): GitHub releases of bhuiyah/ff7-recomp-android
  (pre-releases included, drafts not), the newest above versionName with an .apk asset; checked
  when the launcher opens (6 hours apart) and with Settings > Check now; offered once per version
  (Update now / Later / Skip this version); downloaded to cache/update and installed with a
  PackageInstaller session (REQUEST_INSTALL_PACKAGES; Android asks to confirm). Updates keep the
  game files, mods and saves; they need the same signing key (release key in ~/.ff7recomp, read
  by build.gradle). Each release must raise versionCode. A private repository answers 404:
  "no public releases found".

## 2026-11-14: bottom screen tabs and portraits (v1.1.0)
- CompanionView: header (location, Time, Gil, guide book), tabs Auto | Materia | Map | Items | Key items |
  Extras | « (hides the party column), party cards (face, Lv, HP, MP or ATB/READY in battle, Limit),
  the panel, and the deck (lit boosters in gold). Auto: enemies in battle, map on the world map, items
  elsewhere. Panels scroll by dragging. The tab and « are remembered (prefs "companion").
- companion.cpp adds names from kernel2's text sections (FFNx kernel2_sections, index = kernel
  section - 10), equipped materia with AP to the next level (kernel section 9: u16 thresholds x100,
  FFFF past the last), inventory (0x04FC, id low 9 bits, count high 7), key items (0x0BE4 bits),
  battles/escapes (0x0BBC/0x0BBE), kills, chocobo race wins, countdown, and world-map positions
  (x = low 19 bits, z = low 18 bits; leader 0x0F5C, Tiny Bronco 0x0F6C, buggy/Highwind 0x0F74,
  shown per 0x0C23). Checked against scene.bin, kernel.bin and a mid-game save.
- Enemies: scene record at 0x9A8E9C + 0xB8 * type: element rates (2 weak, 4 half, 5 void, 6/7
  absorb, 0 KO), steal (rate >= 0x80) and drop items, morph, status mask at 0xB0 (a CLEAR bit is an
  immunity: bosses clear Death, Sleep, Confu...; ordinary enemies FFFFFFFF), current status.
- Portraits.java: the faces come from the player's data/menu/menu_us.lgp (cloud, barre, tifa, earith,
  red, yufi, ketc, bins, cido .tex; the face is the top-left 84 x 96 of 128 x 128). Mod HD faces
  (DDS/BC7 in SYW menus) are not used yet.
- The snapshot buffer is now 64 KB, thread-local (UI thread and the booster icons both read it).
- Checked on the Thor with a public save pack (Nexus Mods, FF7 mod 152; kept out of the repo): the
  Highwind marker sits with the party (Junon Area after getting the Highwind), and the countdown
  banner runs in Mako Reactor 1 (timer at 0x0B84 in seconds). A parked chocobo seems to use the
  Tiny Bronco block (0x0F6C) once the Bronco is gone, and 0x0C22 bit 0x01 was never set in ~150
  slots, so chocobo markers do not show; the Bronco's stale position stays after it is lost and is
  correctly hidden by 0x0C23.


## 2026-11-21: frame-rate mods (60/30 FPS Gameplay) work at every frame rate (v1.1.39, #63, #70)
- #70: a Nibelheim reactor scene replayed Tifa's fall and stopped, with 60/30 FPS Gameplay on (we had
  told #63 and #70 to turn it off). Cause: the game adds in-between frames to every field and battle
  animation itself (ffnx_smooth_animation, 2026-11-08), and the mod's animations already have them
  ((n - 1) * m + 1 frames: field 30 -> 59 at x2, KOTR 86 -> 341 at x4, battle 9 -> 33 at x4). Doubled
  twice, motion ran at half speed and CANIM frame ranges (scaled by m) pointed at the wrong poses.
- Fix (src/mods/mods.cpp drop_interpolated_animations): after the overlay is built, each mod file at
  char/*.a, battle/??da or magic/*.a0? is compared with the file below it (the next mod's, else the
  game's own from data/field/char.lgp, data/battle/battle.lgp, magic.lgp). If 75 % of its animations
  are that file with m = 2, 4 or 8 in-between frames, it is left out and logged. Frame counts are read
  in place (IroArchive::read_stored), 0.15 s for the whole mod on a PC. Found by contents, not names:
  60 FPS Animations for ChaOS over ChaOS is caught the same way.
- Measured with the real archives: 60/30 FPS Gameplay alone, 3534 of 3700 files left out (the rest
  are one-frame poses and NinoStyle's own animations that differ from the game's); with ChaOS + its
  60 FPS pack, every ChaOS animation resolves to ChaOS's own file.
- The frame rate: the launcher no longer lets a mod's FFNxConfig ff7_fps_limiter replace Settings >
  Frame rate (the mod's FPS Mode default 3 forced 60 FPS on Original players). A mod whose
  ff7_fps_limiter follows one of its options gets that option set to the frame rate's value (else
  the highest below: 120 FPS takes 60), so its 60 FPS folders and hext flag (0x914B21) match.

## 2026-11-21: Whirlwind Maze green wave at 60/120 FPS (v1.1.40, #69 part 2)
- After 1.1.38 (gust timing) the reporter still could not pass at 60 FPS: "the green wave stops
  halfway across the screen before restarting". Original frame rate worked.
- Cause: in woa_2 / woa_3 the entity "woa2" scrolls background layer 3 (the wave) with BGSCR while
  bank-5 counters count down one per frame (IFUB / DEC / JMPB loops, no WAIT), then resets the
  layer with a BGSCR that lasts one frame (right before the loop's JMPB). FFNx divides every BGSCR
  speed by the frame multiplier m (field.cpp BGSCR divide_get_bank_value), but the countdowns ran
  m times as fast: the wave covered 1/m of its path, and the reset jump was 1/m as well.
  60/30 FPS Gameplay's Flevel fix doubles exactly these values (woa_2: Var[5][16]/[17] starts and
  the last BGSCR x; woa_3: Var[5][5]/[6] and the last BGSCR), found by diffing its woa_2/woa_3.
- Fix (tools/ffnx_edit_android.py, ff7/field/opcode.cpp): opcode-table hooks for SETBYTE and BGSCR,
  only for entity "woa2" in woa_* fields above 30 FPS: SETBYTE of a constant into bank 5 x m (the
  script bytes are restored after the call), and the BGSCR followed by JMPB is not divided (a script
  x4 would overflow s16 for woa_3 at 120 FPS: -13440 x 4).
- Thor, reporter's save edited to start in woa_2 (field 710 at 132,-604 tri 31 from trnad_3's
  gateway): log "counter 16 set to 32 / 8 set to 16"; an 8 s recording at 60 FPS shows the wave
  sweep the whole screen right to left in about 1.5 s per cycle, the same as at Original.

## 2026-11-24: FF8Recomp's features in FF7 (v1.1.45)
- Frame generation (src/ffnx_port/framegen*.cpp, patches/bgfx/0007, patches/lsfg-vk-android; the player's own
  Lossless.dll). Not started at frame rates 60 and 120 (FrameGen.useful): it fits frames to 60 a second.
- DDS mod textures (include/DirectXTex.h on bimg), button swaps (ButtonMap: FF7's xinputBit bits, controller and keyboard),
  aspect 1 (4:3 stretched), one compile at a time under 2.6 GB of RAM, Steam chunk retries, files/steam/dry-run.
- Updates keep compiled files: GameBuild.keepObjects, run_lift.py ends files at fixed functions. kit.liftversion
  1f0ec3994347f60d holds the same C as 3527d294d7b85123 (LEGACY_LIFT: a finished build is only linked again). If run_lift.py,
  gen_extents.py or the manifests change before the release, set LEGACY_LIFT to the new kit.liftversion.
- Android 16's Java heap at 0x02000000 does not touch FF7: the image ends below 0x01000000, and FFNx's block, the
  arena and VM_MOVED are placed at run time in free space from 0x33000000 up (ff7_boot.c, ffnx_guest_static.cpp).
- Not taken: Steam stats (FF7's achievements are bits of stats already), safe_read (FF7's enemies are a fixed array).
- Thor, 2026-11-24 (frame generation with the user's Lossless.dll at Original): field 30 + 30 a second, 42 ms; battle 15 + 45, 95 ms;
  movie 30 + 30, 59 ms. Not started at 60 or 120. Button swap (X as Y opens the menu), aspect 1, Slow 1/4, live buggy marker, mod pictures
  (DDS), save and load state. Full build 458 s; the next one with another lift version 150 s, 0 MB compiled. 1.1.44 -> this: relink only.

## 2026-11-24: frame generation timing (1.1.46; FF9Recomp's findings)
Measured with `dumpsys SurfaceFlinger --latency` on the GameActivity SurfaceView (BLAST) layer, not the log.
- 1.1.45: after a hiccup (menu, state load) frames stayed 90-110 ms behind for good while the log said 42. One made frame is left
  out while they are late: field 64-70 ms, battle 118-121 ms (from drawn to due).
- With that, the 4 ms lead showed 40-48 new frames a second for stretches; 9 and 15 ms: a steady 59.7. Kept 15 (g_lead).
- Made frames are capped by the rate the game means to draw (ff7_framegen_target). Env FF7_FG_LEAD, FF7_FG_TRACE for tests.

## 2026-11-24: unpacked mods' folders listed several at a time (1.1.47; issue #76)
- The reporter's 1.1.45 log (mods on an SD card): 8.4 of 8.9 s of "file lists" was three unpacked mods, Enhanced Stock UI 6.8 s.
- read_dirs_ahead: 8 threads list the active folders of all unpacked mods into g_dirs; add_folder then reads memory as before.
- Thor, real SD card (empty files named as Enhanced Stock UI's and Finishing Touch's folders): whole load 1287-1977 -> 312-361 ms;
  internal storage 411-424 -> 442-450 ms (20 mods, all enabled). Same overrides in the same order (both).

## 2026-11-25: a button over the game opens the panels (1.1.50; issue #87)
- PanelButton.Layer wraps the game's frame in the landscape layout when panel_button is on and no second screen shows the panels.
  The panels (CompanionView) are in the window only while open. arrange() takes the layer apart and resets the panels' LayoutParams.
- Thor (bottom_screen off, on-screen pad on): open, close by X and by the header, drag, place kept after a restart, Menu from the panels;
  `wm size` change with the panels open in Split (tall, then landscape again). Not shown with the second screen on. Java only: no kit change.

## 2026-11-25: any on-screen button can be hidden (1.1.51; issue #88)
- "touch_hidden" (names separated by commas, TouchControls.NAMES): hidden buttons are neither drawn nor pressed; a group's bounds() cover
  its shown buttons only (null when all are hidden). One list for both screen shapes. Buttons shown in Settings and in the layout screen.
- Thor: list, Show all, layout screen without the D-pad; hidden Y opens no menu, shown Y does; Split (`wm size 1500x1500`, bottom_screen off)
  with some and with all hidden. The narrow Split branch (panels above the pad) was not reached. Java only: no kit change.

## 2026-11-25: mods' shaders on OpenGL ES (1.1.52; issue #89)
- Shader mods (PSX Battle Shadows and Vertex Snapping) ship FFNx's PC variants (*.vk, *.gl, *.d3d11, *.d3d12). The OpenGL ES renderer loads
  *.gles, so they did nothing there. shader_gles_mods.cpp: where a mod replaces X.vk.* and not X.gles.*, getShader takes the mod's SPIR-V
  through SPIRV-Cross (bgfx's copy, ffnx_spirv) to ESSL 3.10; shader_gles.cpp lists what differs. A shader it cannot convert: our own is used, with a log line.
- PC test: all 43 of our *.vk.* convert, compile (NDK glslc, GL) and have the interface of the shipped *.gles.*; clean under ASan.
- Thor (GLES): a stand-in mod (recoloured, vertices snapped; FFNx.flat/smooth .vk) in field, swirl and battle; FF7_TEST_GLES_FROM_VK=1 (every shader
  converted) in field, FMV, swirl and battle. The PSX mod itself was not tried. One of four such swirls (after 8 minutes on a text box, a screencap
  running) ended with a fault in Android's own UI thread (libhwui -> libGLESv2_adreno); three repeats did not.

## 2026-11-25: a model without its head piece no longer closes the game (1.1.53; issue #67)
- The game's loader skips a model piece it cannot load, and drawing skips it too. Thor, Cloud's RSD pointing at a missing .P
  (game/direct/char): body piece or an extra chest piece, no crash; head, SIGSEGV at 0x4 in FFNx's ff7_internal_blink_eye, which
  read the head's piece unchecked. Checked now: Cloud is drawn without a head.
- The reporter's abort (1.1.34, "free of a corrupt or foreign guest block", drawing after a save state load) was not the missing
  ABDE2.P logged above it: it fits ffnx_guest_scratch freeing a buffer of the replaced game heap, fixed in 1.1.43 (#77). Not replayed
  with the reporter's mods.

## 2026-11-25: panels over the game, follow-ups (1.1.54; issue #87)
- No X any more: the header's arrow or a tap (not a drag, not on an on-screen button) on the game beside the panels closes them
  (PanelButton.Layer.dispatchTouchEvent; TouchControls.takes). The button is away while they are open.
- Controller > Open the panels with: Off, Start, L3, R3 ("panel_key", GameActivity.panelKey, after the button swaps). Acts on release; the
  game does not get that button then. With Select or the other stick's button held it passes (Select + Start leaves the game), and where no
  panels can open (a second screen has them). Also hides/shows Side by side's panels. Works without the on-screen button.
- The panels keep clear of system bars that stay visible (Layer.clearOfBars). The reporter's missing bottom row was not reproduced: at
  2560x1600 it shows. "Second screen buttons" off hides it; its text now says it also counts on the only screen.
- Thor (`wm size 1600x2560`): all of the above except a bar that stays visible. Java only: no kit change.

## 2026-11-25: panels over the game before a game is loaded (1.1.55; from FF8Recomp)
- The panels are blank until a game is under way and had no close arrow then. It is drawn there and takes its touch.
- Thor (1600x2560): opened and closed by the arrow during the opening credits, and again in the field.

## 2026-11-26: crash reports keep Android's own record (1.1.56; issue #90)
- ff7_crash.c caught SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT, wrote its dump and _exit(128+sig): debuggerd never ran, so no tombstone,
  and ApplicationExitInfo filed it as EXIT_SELF (status 134) with no trace. Reports.java's tombstone.pb was never filled for these.
- #90's second log (1.1.55, Mali-G57 / MT6789, Vulkan, 28 mods, entering battle scene 68) is an abort() on one of libGLES_mali's own
  threads; the driver's abort message is only in the tombstone, which was lost.
- Now: the handlers ours replaced are kept; after the dump the old one (debuggerd) runs, then the default action, so the process dies by the
  signal: tombstone with the abort message, ApplicationExitInfo REASON_CRASH_NATIVE, "crashed (native)" in Report a problem, tombstone.pb in the zip.
- FF7_TEST_ABORT=<s> (env.txt): a side thread aborts with a message after s seconds (__android_log_assert), like a driver does.
- Thor: with FF7_TEST_ABORT=15, ff7.log has the usual dump, logcat "Abort message: 'FF7_TEST_ABORT: ...'", exit-info APP CRASH(NATIVE)
  status 6, and the report zip's tombstone.pb holds the message. A normal start after it ran.
## 2026-11-26: Vulkan pipelines kept on disk (1.1.57; issue #90)
- #90's third report (1.1.56) had the tombstone: SIGABRT, "Pointer tag for 0x2b00000000 was truncated" (bionic free() of an untagged
  pointer) on an unnamed libGLES_mali worker thread (frames just past cmpbe_v2_compile_multiple_shaders) while the render thread
  waited in vkCreateGraphicsPipelines -> cmpbe_v2_compile_multiple_shaders. A Mali compiler bug; reporter: Vulkan + all mods only, low free RAM.
- FFNx's bgfx callback (cacheReadSize/cacheRead/cacheWrite) kept nothing, so every launch recompiled every pipeline. Now kept in
  <files>/pipelinecache/<fnv1a(ro.build.fingerprint|ro.vendor.build.fingerprint)>/<id>.bin (src/ffnx_port/pipeline_cache.cpp), Vulkan
  only; other build folders removed, folder restarted above 4000 files. FF7_TEST_NO_PCACHE=1 turns it off. Mode 0700: adb shell can't list it.
- Thor: 1st launch "(0 kept)", 2nd launch "(8 kept)" + "1 loaded"; game renders normally.
## 2026-11-26: OpenGL ES program binaries kept on disk too (1.1.58; issue #90)
- #90's reporter plays on OpenGL ES (Vulkan is slow on their Mali) and asked for 1.1.57's cache there. bgfx's GL renderer hands
  each linked program's binary (glGetProgramBinary) to the same callbacks; FFNx now keeps them too (<id>.glb next to Vulkan's <id>.bin;
  ff7r_pcache_* take a gl flag). Mali's GLES and Vulkan share the shader compiler, so a program built once is no longer linked again.
- patches/bgfx/0008: upstream bgfx trusted glProgramBinary blindly; now it checks GL_LINK_STATUS and links from the shaders when the
  driver turns a binary down (another driver build, a bad file).
- Thor (Adreno), OpenGL ES: 1st launch 8 -> 31 kept (23 programs stored), 2nd launch "1 loaded", renders normally; Vulkan still loads.
## 2026-11-26: the stray write behind #90's crashes (1.1.61; issue #90)
- #90's last reports (Mali, Vulkan and GLES) died in libhwui's RenderThread on a heap pointer with its low 32 bits zeroed; an
  earlier one in bionic free() ("Pointer tag for 0x2b00000000 was truncated"); the Thor once in libhwui too. Something in the
  process stored 4 bytes past its own heap block.
- ASan APK (tools/asan/setup.sh, gradle -PbundleGame=ON -Pasan=ON; FFNx, bgfx and the runtime instrumented, the lift not):
  wrap.sh with the NDK's ASan runtime, debuggable, release-signed. On the Thor (Android 13, FPAC) ART died with SIGILL at
  autiasp in ASan's prctl interceptor: ART resets the PAC keys (PR_PAC_RESET_KEYS) inside it. tools/asan/prctl_shim.c, preloaded
  first, does prctl as a plain unsigned syscall.
- Caught at once with the Tsunamods set (external sfx on), twice:
  - heap-buffer-overflow WRITE 4, 4 bytes after FFNx's 420-byte sfx_state (5 x ff7_field_sfx_state, sfx_init):
    ff7_sfx_set_volume_on_channel <- sfx_menu_force_channel_5_volume <- ff7_engine_exit_game_mode. The volume, panning and
    frequency setters indexed sfx_state[channel] with the game's 1-based channel, so channel 5 landed past the end.
  - WRITE 4, 24 bytes after it: ff7_sfx_stop_channel(6) (sound_id = 0) <- ff7_sfx_stop <- sfx_operation_battle_swirl_stop_sound,
    every battle swirl. ff7_sfx_load_and_play_with_speed also plays on channel 6 through ff7_sfx_play_on_channel.
- Fix (tools/ffnx_edit_android.py): sfx_state has 7 entries (channels 1..6 and a spare), setters use channel - 1, stop/play
  check the channel. Upstream FFNx has the same code; on Windows the stray store just lands in other heap data.
- Thor, ASan build after the fix: start-up, menus, field running, battle swirls, battles and escapes in Mako Reactor 1 with
  encounters on: no ASan report.

## 2026-11-26: two mods' halves of one field (1.1.62; issue #91)
- #91's next reports (1.1.61, Samsung S24 Ultra, Echo-S voices on with ChaOS) crashed in sub_0060CE26 (the field's model
  animation update, called from the field loop through 0x60BB58): `mov edx, [ecx+8]` with ecx = model[10].anim_frame_object
  (+0x178 of the 0x190-byte field_animation_data at [0xCFF738]), 0 or junk. Both reports: edx = 0xFA0 = model 10.
- Cause: ChaOS's "BETA: Resized Models" option (RSP, off by default; its description says it crashes with gameplay mods)
  ships ResizedProject/flevel.lgp/<field>.chunk.3 for 693 fields: model lists (flevel section 3) made from the original
  scripts. FFNx's ff7_read_field_file applies a chunk on top of whichever field file wins, here Echo-S's voiced ones. In 39
  fields the scripts' model count (script header byte 3) and the chunk's (section 3, u16 at +2) differ, e.g. fship_12 (the
  Highwind from the world map) 14 against 10, yufy2 and blin671b 11 against 10. The model table is allocated for the list's
  count, so the scripts' extra models are past its end. Same on Windows (ChaOS's own warning).
- Reproduced on the Thor (1.1.61, the reporter's mods, a save moved into fship_12: savemap +0xB96 = 67 in every used slot,
  since Enhanced Stock UI's load menu starts on the latest one): FAULT at guest 0x8 in 0x0060CE26 on the first frame.
- Fix (tools/ffnx_edit_android.py, file.cpp): a chunk.3 whose model count differs from the scripts' is left out for that
  field, which keeps the model list of the file it came with; logged as "[mods] <field>.chunk.3 lists N model(s), but the
  field's scripts use M: left out".
- Tools: scratch iro_batch.py (many IRO entries in one adb exec-out) and fmodels.py (script vs model loader counts).

## 2026-11-27: Battle+ and Enhanced Stock UI's battle names; the help text after the reels (1.1.63; issue #93)
- Battle+ hid the party's names and Enhanced Stock UI's mini avatars in battle. ESUI's BattleView\BAv1 (mini avatars) saves
  each party member's savemap bytes +0x0F..+0x12 at battle start (hook 0x5BCFD0 -> 0x9144B3), writes an avatar glyph into
  +0x0F (the Limit gauge byte, just before the name) and points the name draws at +0x0F (6DD43F/6DD48D/6E1393 = 9B); the
  battle end (0x6CF6C6 -> 0x914592) puts the bytes back. Battle+ wrote 0xFF (the end of a string) to +0x0F every frame,
  in battle too. Fix (boosters.cpp): the savemap Limit byte is only written outside battle (not MODE_BATTLE/MODE_SWIRL);
  the battle's own gauge (0x9A8DC0) is what Battle+ fills in battle.
- With ESUI's "No Help/Action Boxes" (its default, nbb/hbb), the battle help text was gone after Tifa's or Cait Sith's
  reels until the game restarted. ESUI's reels code (BattleViewOptimised 913FC0, called from 0x6E3162 and 0x6E2447)
  sets the high byte of three Y positions to 2 (off screen): 0x91C343, 0x6E1864 (code: the status text row) and 0x91D0EB
  (the help box). With stock help boxes 0x914B3D = 1 puts them back at once; the no-box folders leave it 0 and their
  per-frame hook (HelpBoxesNoneOptimisedStatus 914B3F, from 0x6DD048) only puts back 0x6E1864. Nothing writes 0x91D0EB
  again (a scan of the patched code), so it is ESUI's own; it should do the same on Windows. Fix (boosters.cpp): in
  battle, with that code loaded (bytes at 0x913FC0) and 0x914B3D = 0, 0x91D0EB is put back to 1 each frame.
- Reproduced both on the Thor with 1.1.62 and the reporter's ESUI options (save 2 slot 12, a world map battle, Battle+
  on); checked with 1.1.63.

## 2026-11-29: launcher, touch and lighting requests; chibi heads (1.1.64; issues #92, #94-#98)
- #92 (Cosmos Gaia on OpenGL ES, models invisible): Gaia turns FFNx lighting on; the GLES lighting shader's IBL cube
  samplers were never bound without IBL maps and stayed on unit 0 next to a sampler2D -> GL_INVALID_OPERATION on every
  lit draw. ffnx_edit_android.py now binds a 1x1 black cube there.
- #96: Settings > Game options > Advanced lighting (FFNx enable_lighting) without a mod; once set it wins over mods.
- #97 (NinoStyle Chibi: heads of Barret / Red XIII / Cait Sith glow white): FFNx 8a1e9afe draws a head's first
  textured groups unlit at full white as eyes and mouth; in the chibi heads the first textured group is the whole face.
  A group counts as an eye or mouth only when it is small next to the head (<= 1/4 of its triangles, <= 1/2 of its size).
- #94: option pictures in Mods > Options (mod.xml Option PreviewFile), a dot beside Mods / Get mods when installed mods
  have updates, Get mods > Latest (newest first; the date leads each row so it is never cut off) and Updates.
- #95 / #98: touch left stick, floating sticks with sized areas, buttons moved and sized one by one, snap grid,
  Vibrate when pressed (System / Always / Off), Hide them after N s; hold-confirm auto-fire follows the button
  Config > Customize gave OK (ff7_pad_remap, as #34).
- Checked on the Thor (release build): Chibi models on GLES (Sector 7 slums, Barret and guards lit normally; Cloud's
  face fine), lighting switch on GLES (models drawn) and Vulkan (lit vs flat), option pictures switch with the choice,
  Latest dates, update dots, layout editor (sticks, areas, one-by-one, grid), floating stick walking in a field,
  auto-hide after 3 s, vibration (CLICK effects logged by vibrator_manager). Auto-fire remap checked by reading only.

## 2026-11-29: Settings opens as its own page (1.1.65; FF8Recomp 0.2.10 parity)
- The menu entry reads "Settings ›". Opening it swaps the left menu window for one with "‹ Back", a "Settings" label and
  a table of contents (one entry per heading(); a repeated heading, "Controller", is listed once). A tap smooth-scrolls
  to the heading. The page's scroll listener highlights the section being read (the last heading at or above the top,
  or the last entry at the very end), and requestRectangleOnScreen keeps it in view.
- Back, B and system back (onBackPressed) return to the page before Settings, with focus on the Settings entry. The left
  ScrollView goes back to the top when the windows swap (the long contents list had left the title cut off); FF8 told.
- Checked on the Thor (release build): jump to Display, scroll-follow down to Mod cache, Back entry, B, system back.

## 2026-11-30: FFNx's lighting table was never read (1.1.68; issue #96 follow-up 3)
- #96: with Advanced lighting on, field shadows fell through to the rooms below in stacked fields (Fort Condor's
  shop and inn: three shadows on the lower floor under Cloud and the two shopkeepers). FFNx reads its lighting table
  from game/lighting/config.toml (external_lighting_path); its own CMake installs misc/FFNx.lighting.toml there, but
  our APK left it in the game folder as FFNx.lighting.toml, so the per-field shadow fades/areas (convil_1 and ~45
  others) and the battle-stage texture exclusions never applied. GameInstall.writeLightingConfig now writes
  lighting/config.toml from that copy before each start.
- New Settings > Game options > Shadow detail (ff7r_shadowmap_resolution, kept out of FFNx.toml): the table's
  shadowmap_resolution, 4096 by default, Medium 2048, Low 1024, for weaker GPUs (the reporter's Mali-G57).
- Checked on the Thor (release build): lighting/config.toml written, Low vs High visibly blurrier vs sharp shadows
  (proves FFNx reads the file). Fort Condor itself and the 2x-speed shadow flicker were not reproduced here.
- Same mismatch remains for FFNx.SFX/music/voice/ambient/time/vibrate tables (upstream: sfx/config.toml,
  music/vgmstream/config.toml, voice/, ambient/, time/, vibrate/ff8/*.toml, data/FFNx.multibyte.toml). Not changed:
  each affects audio and needs its own test.

## 2026-11-30: field shadows on lower floors, shadow flicker when sped up (1.1.69; issue #96 follow-up 4)
- #96 (still on 1.1.68): shadows still reached the floor below in Fort Condor. FFNx's fade with the height between a
  model and the walkmesh under it (FFNx.pcf.sh, shadowmap_fade_start_distance / shadowmap_fade_range) is compiled only
  for `BGFX_SHADER_LANGUAGE_HLSL > 400` (Direct3D 11), so the table that 1.1.68 started reading did nothing on Android.
  ffnx_edit_android.py builds it for SPIR-V and ESSL 3.1 too (textureGather on tex_4, the shadow map bound without
  comparison in drawFieldShadow). Mods ship FFNx.field.shadow.* built for PC (the reporter's set converted a mod's
  .vk copy for GLES): mods.cpp no longer redirects shaders/ffnx.field.shadow.*.
- Sped up (frame skipping), Renderer::drawToShadowMap still submitted to view 0 on frames that are never shown, so a
  shown frame's shadow map held the shadow casters of the skipped frames too (the reporter: big shadows flickering at
  2x-8x in Wonder Square). It now returns on skipped frames, like draw().
- Checked on the Thor (release build, Fort Condor inn from the public save pack): with the table's fade set to 0, the
  new shader takes Cloud's own shadow away and the old one does not, on Vulkan and on OpenGL ES (patch brightness 41.7
  vs 37.4, controls identical); with the normal table the room looks the same as before. The flicker did not show in the
  inn at 2x on 1.1.68 either (not reproduced; fixed from the code path).

## 2026-11-30: 2.0 tested on the Thor (held for the joint FF7/FF8/FF9 launch)
- Profiles: using the Chibi setup made a "Chibi" profile with exactly its 4 mods on, in order. Switching back to Default
  restored profile.xml byte for byte (md5 0015c88b). Rename moves the file, the name and active.txt; Delete keeps the
  mods installed.
- A setup with a missing mod (test setup: ESUI + Compact Battle UI, 820 KB): the download dropped into place 2, on,
  through ModLibrary.placeDownloaded. Too fast to see the "waits for" line.
- Community, against wrangler dev through adb reverse (files/community_url.txt; cleartext allowed for loopback only):
  - the list loads; Like counts once and shows "Liked"; Use makes the profile and counts a use;
  - Share puts the right name, description, app version and mods in order in the review queue;
  - "Shared from this device" shows Waiting for review; Withdraw deletes it on the server.
- Speed (FF8Recomp #18 parity): the 1.5x start speed logs "speed 1.5x (button steps 1)", the badge shows 1.5x, and
  frames run at 90 FPS. The bottom-screen Speed button steps 1.5 -> 2 -> 3 -> 1 -> 1.5, and its label and the badge agree.
- On-device build with the new kit: 490 s (the PGO device clang; build_device_clang.sh needs config/clang-device.profdata.gz
  in a worktree, or it rebuilds clang without PGO).
- versionCode: the Thor got a 140 test build, so 1.1.x continues at 141; 2.0 ships as 160.

## 2026-11-30: missable warnings (2.0; FF9Recomp 1.0 parity)
- The panels' Auto tab shows a gold "Can be missed here: N" strip while the story is in a stretch with things that
  can't be had later. Tap it to open the list ("Before you leave <place>:"). A stretch seen for the first time opens by
  itself once (companion prefs miss_seen), or flashes "see Auto" on another tab. Settings > Screen > Missable warnings
  (default on) turns it off.
- Keyed on the Game Moment (savemap +0xBA4, companion JSON "gm"). FF7_TEST_GM=n in env.txt makes the panels think the
  story is at n, and nothing is marked seen then.
- Missables.java has 12 stretches. Values come from FF7 Ultima's Game Moment list (github.com/maciej-trebacz/ff7-ultima,
  src/ff7GameMoments.ts; it matches our achievement anchors); items from almarsguides and jegged, checked against
  ff7tk's field item conditions.
- Spoiler-free: only places the player is already in, no reasons. Left out: Aeris's gear and manual (a deadline would
  spoil the story), the piano tune (needs a reason), shop stock (no place).
- Checked on the Thor (2.0 test build, versionCode 142):
  - 260 (Shinra Building): the strip appears and the list opens by itself; a tap closes it and shows the items view;
  - 1620 (Northern Crater): works the same;
  - the save's real moment (Mako Reactor 1) shows no strip.

## 2026-11-30: 2.0.1, the touch battle menu (all ports), Battle+ revives, 120 FPS on a 60 Hz screen
- Touch battle menu (src/ffnx_port/battle_menu.cpp, CompanionView "bm"; Settings > Screen > Touch battle menu, on by
  default). In battle the Auto tab is the game's own battle menu drawn for touch: an enemy strip (HP, weakness chips; a
  tap opens what Sense would tell), whose turn it is with portraits and ATB, the commands as big buttons (the first one
  across the top; Limit there, flashing, when the game puts it there), lists in two columns, and targets with Weak x2 /
  Half / Immune / Absorbs for the chosen spell's element. A tap never acts on its own: the game thread presses the D-pad
  one step at a time toward it, measuring the game's cursor after each step, then OK. The game's cursor (pad or touch)
  is drawn as the gold outline and hand.
- The menu, found in sub_006DB0EE (the battle menu frame function) and its window handlers (table 0x91E6B8; windows are
  0xDC2068[i], handler i runs while it is 2):
  - 0x91EF9C s16 the open window: -1 none, 0 choosing a target (the targeting update 0x6E6291 runs only then), 1 commands,
    2 Change, 3 Defend, 4 E.Skill, 5 Item, 6 Magic, 7 Summon, 0x18 Limit; 0xDC3C7C the slot choosing.
  - 0xDBA498 + 0x440 * slot: +0x1B the Limit gauge as drawn, +0x4C 16 commands x 6 bytes (column c row r at c*4+r), +0xAC
    Limits (attack - 0x80, 0x7F ends), +0x108 spells, +0x2C8 summons (attack - 0x38), +0x348 E.Skills (attack - 0x48),
    8 bytes each (index, MP cost, ...; 0xFF empty).
  - 0xDC20A0 + 0x700 * slot: cursor blocks of 0x38 (commands +0, Item +0x38, Magic +0x70, Summon +0xA8, E.Skill +0xE0,
    Limit +0x118): +0 column, +4 row, +8 columns, +0x14 first row shown.
  - 0x9AC354: 320 battle items x 6 (id, count, target flags, restrictions: bit 1 = not in battle).
  - Targets: 0xDC3C9C the actor under the hand, 0xDC3C90 the mode, 0xDC3C60 who can be chosen. The hand moves by where
    actors stand: Up/Down within a side (stopping at the ends), Right to the other side; presses during an enemy's attack
    are dropped, so the steering retries once and then turns round.
  - Names: kernel2 section 8 (commands) and 9 (attacks; Limits at 0x80+), elements from kernel section 2 (+0x18).
- Battle+ revives: pressed after a KO, it filled HP but left Death (status bit 0) set, so the member lay there with full HP
  (the user's report). It now clears the bit too; checked on the Thor: Cloud got up with full HP and his ATB filled.
- 120 FPS on a screen held at 60 Hz (Android's refresh-rate setting at 60, or power saving) ran the game at half speed
  ("slow motion", the user on the Thor, whose screen was set to 60 Hz: peak_refresh_rate 60). Play now starts at 60 FPS
  then and says why (LauncherActivity.playFps). The released 2.0.0 ran the same battle at 60 FPS too: not new.
- Checked on the Thor (release-signed test builds, Mako Reactor 1 from save 1): Attack, Item > Potion > Cloud, Magic >
  Thunder > Sweeper (Weak x2 shown), Limit > Braver > Sweeper (136 damage), Defend, enemy details, Back; the cursor follows
  the pad; a Limit filling shows LIMIT!, the flashing bar and portrait frame, and Limit in Attack's place.

## 2026-11-30: 2.0.2, the battle menu where you want it (the user)
- Settings > Screen > Battle menu: Second screen only (default), Both screens, or Main screen only. Underneath it is
  two prefs, battle_menu (the touch menu) and battle_menu_hide (the top screen's windows off while it shows).
- Second screen only: while CompanionView draws the touch menu it calls nativeBattleMenuShown every frame;
  companion_render.cpp then sends every battle 2D draw inside the window band (y >= 330 in the game's 640x480) to view
  248, an 8x8 offscreen target. The action name box and the target hand (above the band) stay. Half a second without a
  call (panels hidden, another tab, a single-screen overlay closed) and the windows are back.
- The turn strip now shows the other members' HP too (the top screen's HP window may be gone).
- Checked on the Thor (release-signed): a battle with the top screen clean (the Item list too) while the bottom screen
  worked; the Materia tab brought the windows back at once; the three choices store true/true, true/false, false/false.

## 2026-12-01: 2.0.3 (#96 OpenGL ES shadows on Mali, #99 vibration, #100 Steam sign-in)
- #96: since 1.1.69 the field shadow shader uses textureGather (the per-floor fade). bgfx's GL renderer writes
  `#version 300 es` unless a shader uses images/compute, and textureGather is ESSL 3.10. Adreno compiled it anyway;
  Mali (reporter's Galaxy A15, FFNx.log: "No matching function for call to 'textureGather'") refused, so no field
  shadows at all on OpenGL ES. patches/bgfx/0009 asks for 3.10 when the code has textureGather. Checked on the Thor
  (GLES, Advanced lighting, Sector 1 platform): shadows drawn, no shader errors.
- #99: VibrationEffect.EFFECT_CLICK on vibrators without a native click (plain motors, the A15) falls back to a ~10 ms
  pulse that one press can't be felt through. Haptics uses the click only when areAllEffectsSupported says YES, else
  a 35 ms pulse at full amplitude.
- #100: blank sign-in panel then "disconnected from Steam". Each Session built its own SteamConfiguration, so the
  server JavaSteam marked bad on a drop was forgotten and the retry (the player trying again) went to the same CM.
  One shared CONFIG now, and connecting / starting the QR session tries up to 3 servers. Checked on the PC with
  JavaSteam 1.8.0: fresh configs pick the same server 3 times after marking it bad; the shared one moves on.

## 2026-12-01: 2.0.4 (#96 field shadows on Mali OpenGL ES, #99 vibration strength, side panel layout)
- #96: 2.0.3's shader compiled on the reporter's Mali-G57 (no FFNx.log errors), yet field shadows were still gone on
  OpenGL ES only (Vulkan fine on the same phone, OpenGL ES fine on the Thor's Adreno, 1.1.68 without the per-floor fade
  fine on that phone). The fade's one OpenGL-ES-specific step is reading the shadow map's depths back (textureGather
  on the D32F map). fieldShadowData.w (unused by FFNx) now leaves the fade out; FFNx sets it for ARM GPUs on OpenGL ES
  (bgfx caps vendorId), so Mali gets 1.1.68's field shadows without the fade. FF7_SHADOW_FADE=0/1 in env.txt forces
  it; FFNx.log says "FF7Recomp: field shadow fade on/off". Checked on the Thor (GLES): Adreno logs "on", forced "off"
  logs "off", shadows drawn both ways in Mako Reactor 1.
- #99 vibration: Settings > On-screen controls > Vibration strength: Light (EFFECT_TICK / 25 ms at 140), Medium
  (2.0.3: EFFECT_CLICK / 35 ms full), Strong (EFFECT_HEAVY_CLICK / 70 ms full). Thor: Strong played HEAVY_CLICK.
- #99 side panel: group and button offsets were fractions of the pad view's own width and height. With the side panel
  the view is the smaller game picture, whose width shrinks more than its height, while button sizes follow the
  shorter side, so a layout made one button at a time came apart. Offsets now scale from the window
  (android.R.id.content) by the same factor as the buttons (TouchControls.offsetScale); full window unchanged.
  Thor with the reporter's layout: side panel open = the full-window layout scaled by 0.75.
- tools/ffnx_edit_android.py is not idempotent on an already-edited tree (an old edit is superseded by a later one,
  and re-runs duplicated code in ff7_opengl.cpp). Use tools/ffnx_prepare.sh (reset to the pin + every transform once).

## 2026-12-01: 2.0.5 (#96 field shadows on Mali OpenGL ES, the real cause)
- #96: 2.0.4 left the fade out on Mali GLES (FFNx.log "field shadow fade off") and the reporter's Galaxy A15 still had
  no field shadows. The cause was 2.0.3's patches/bgfx/0009: only the field shadow FRAGMENT shader (it has
  textureGather) got `#version 310 es`; its vertex shader stayed `300 es`. OpenGL ES won't link stages of different
  ESSL versions (Mali: L0101 "All attached shaders must be compiled with the same language version"); Adreno links
  them anyway. bgfx only BX_TRACEs a failed link (seen with renderer_debug only) and drops the program, so the shadow
  pass drew nothing with no error. 1.1.68 worked on that phone because a mod's field shadow shaders (converted from
  .vk, both stages the same version, no textureGather) replaced ours; 1.1.69 stopped redirecting them.
- 0009 now writes `#version 310 es` for every shader when the context is ES 3.1 (BGFX_CONFIG_RENDERER_OPENGLES=31,
  the EGL context bgfx asks for), so all stages, ours and converted mod shaders, share one version.
- 2.0.4's fade-off on ARM GLES is kept for now (it was not the cause; the fade itself is unverified on Mali).
- Checked on the Thor (release build, GLES, FF7_TEST_NO_PCACHE=1 so every program is compiled and linked anew):
  credits, mod text screens, opening movie, Sector 1 station with Cloud's and a guard's field shadows drawn, no
  shader errors in FFNx.log. Mali itself not available here.

## 2026-12-01: 2.0.6 (#96 shadow fade back on Mali GLES and once per pixel; #99 Firm vibration)
- #96 after 2.0.5: shadows back on the reporter's Mali-G57 with GLES, flicker fixed, but shadows reached the floor below
  again (2.0.4's fade-off on ARM GLES was still in place) and Advanced lighting cost ~5 FPS in heavy scenes.
- The fade ran inside sampleShadowMap, i.e. per PCF tap: 16 textureGathers and 64 light-to-world transforms (plus a
  mat4*mat4 each) per shadowed pixel. It is now fieldShadowFade(), once per pixel at the PCF centre, applied as
  mix(pcf, 1, fade): all 16 taps' weights sum to 2704, so this equals the per-tap mix with one fade value.
- The fade is on everywhere again (2.0.4's reason for turning it off on Mali was disproved by 2.0.5). FF7_SHADOW_FADE=0
  in env.txt still turns it off.
- Checked on the Thor (release build, Advanced lighting on, Sector 1 station, FF7_TEST_NO_PCACHE=1): GLES with fade
  start -100000 (forced fade): no field shadows; fade start 0: Cloud's shadow faded (height math works); normal table:
  shadow drawn; Vulkan with the normal table: shadow drawn. FFNx.log "field shadow fade on", no shader errors.
- Advanced lighting is OFF in the Thor's normal setup: a shadow test must SET ffnx.enable_lighting true (clear it with an
  empty value afterwards). Without it the screenshots are identical whatever the lighting table says.
- #99: Settings > On-screen controls > Vibration strength gets Firm between Medium and Strong (stored as 3, so saved
  0/1/2 keep their meaning): 50 ms at full strength on plain motors; HEAVY_CLICK on motors with native click effects.
## 2026-12-01 (2.0.7: touch battle menu fixes; battle save states resumed after a fresh start)
From FF8 0.4.0 and 0.4.3's findings, checked on FF7:
- **The last press of a tap** (OK, or Cancel for Back) used to end the tap; when the game ignored it (an attack
  playing, the battle paused) the tap did nothing. battle_menu.cpp now looks at the window 20 frames later:
  unchanged window and turn = pressed again, up to 12 times (~4 s). A tap also ends when another member's turn
  comes up, so a retry can never act for the next character. Checked: ~55 ordinary taps never needed a retry (no
  double presses); battle paused + Limit tapped: 6 retries, and after unpausing the Limit list opened once.
- **A command tapped while the cursor was on Change row or Defend** did nothing (G_CMD wanted window 1); it now
  presses Right / Left back into the commands first.
- **Choosing a target** assumed Up/Down along a side and Right to the other side. A back attack mirrors that (Right
  moves between the party, Left reaches the enemies), and the enemies' Up/Down order follows where they stand, not
  their index. Target steering now assumes nothing: a direction is kept while it moves the hand; when it does
  nothing twice or only bounces the hand back, the next one is tried (Down, Up, Right, Left), up to ~60 presses.
  Checked: back attack (Attack and Braver on the Sweeper, Big Shot on the second Grunt), a front battle with the
  enemies attacking (Attack on the Sweeper), Potion on Barret.
- **Save states resumed in another run** (FF8 0.4.3): FFNx's native functions handed to the game get win32hle VAs in
  first-use order, and game memory keeps them; a state resumed after a fresh start could call another function.
  Ported FF8's fix: patches/pcrecomp/0022 (win32hle_register_at, fixed range 0x7F800000-0x80000000),
  src/ffnx_port/shim_ids.cpp (VA = FNV of the pool signature + the function's .symtab name; a state lists them and a
  load places any missing), guest_abi.h's pools hand out that VA. ff7_overrides' `target >= SHIM_LO` covers the new
  range. Checked: battle state saved in run A, force-stop, resumed in run B: "[shims] state: 285 functions, 0 placed
  now, 0 missing"; Attack, Braver, Big Shot and Potion by touch. States made before 2.0.7 keep the old numbers.
- **ff7_savestate.c MAX_HOOKS 8 -> 16**: 9 hooks were registered, so the last one was silently dropped.
- Not an issue on FF7: FF8 saw every turn choose Attack after loading a mid-battle state. FF7 waited for input
  (35 s idle on Cloud's turn, 30 s on Barret's) after both a same-run load and a fresh-start resume.

## 2026-12-01 Lossless.dll without the Vulkan shaders; second Steam download (2.0.10; from FF8 0.4.6, FF8 #26)
- FF8 found Lossless Scaling's beta branch (and its Steam China depot 993092) ships a 5.4 MB Lossless.dll with no
  SPIR-V: the shaders moved to lsfg-vk.dll (RCDATA 1-98, for lsfg-vk 2, not usable by this engine). Public and the
  "lsfg-vk" branch still have the old 7,521,280-byte Lossless.dll.
- Ported: FrameGen.fromSteam tries public, lsfg-vk, legacy_3.1 (SteamFiles.losslessBranch) and keeps the first
  Lossless.dll with the shaders; steamchina depots are skipped; FrameGen.check names a picked lsfg-vk.dll and, for a
  shaderless Lossless.dll, points at this button or Steam's Betas > lsfg-vk.
- Also: since 2.0.8 every Steam connection shares SteamLink.Session.CONFIG, and SteamFiles closed its cdn.Client,
  whose close() shuts down that configuration's OkHttp dispatcher; the next Steam download in the same run failed
  ("executor rejected"). The cdn.Client is no longer closed.
- Tested on the Thor (one process, pid unchanged): TestControl STEAM_DOWNLOAD edition lossless branches beta,lsfg-vk:
  beta refused with the new message, lsfg-vk added; then the default order: public added (SHA-256 626b196d...f0eb,
  7,521,280 bytes, same as lsfg-vk's); then the launcher's "Get Lossless.dll from your Steam": added, frame
  generation on. User setup restored afterwards (frame generation off, no Lossless.dll). Not tested: picking a file.

## 2026-12-02 Mod Trimmer (2.0.12, #106 part 3)
- Options > Trim… deletes a mod's files that its chosen options never use (src/android/mod_trim.cpp, launcher
  only; the game and the kit are unchanged). Removable = under a declared ModFolder/Conditional that is inactive
  and under no active one. Always kept: files outside declared folders (mod.xml, hext/, previews, readme), mods with
  no declared folders, a declared root folder, PreviewFile pictures, and folders whose ActiveWhen depends on
  ffnx_* keys, GameLanguage, options tied to ff7_fps_limiter (the launcher sets them to match the frame rate) or
  options another installed mod's <Compatibility> Setting sets (TheirID). Tri-state evaluation: unknown = keep.
- .iro: kept entries copied as stored into <mod>.trimming (version raised to 0x10001 for 8-byte offsets), read back
  (names, flags, lengths, FNV-1a of each entry's bytes) and only then renamed over the mod; free space checked
  first. Folder mods: files unlinked, emptied folders removed.
- Trimmed mods: files/mods/trimmed.json {file: stamp, options}; the options are locked in every profile and setup
  (ModLibrary.Mod.lock) while the stamp matches; a reinstall frees them. ✂ on the Mods row.
- Tested: device unit test (synthetic folder + v0x10000 .iro with every rule kind) and in the app on the Thor with
  app-owned copies (folder 6 files, .iro 7 files; kept .iro entries byte-identical). Files adb pushed belong to the
  shell user and the app cannot delete them: such a folder trim reports it and no longer locks the options.
  Ninostyle Chibi plan (not run): 8956 files, 649 MB of 1.75 GB.

## 2026-12-07: 2.0.22 -- field model lists, D-pad in the dual-screen battle menu, catch-up, #115-#123
- Field model lists (#122 + the maintainer's own crash, nmkin_2): the #91 check left out ANY chunk.3
  whose count differed from the scripts' and fell back to the field's own list. New Threat 1.5's
  cargoin has scripts for 6 models and a list of 8 (own 5); with ChaOS above Echo-S, nmkin_2's
  scripts (Echo-S) use 3 and ChaOS's list has 2 (own 2). Both crashed animating a model never
  loaded (0x60CE26 / 0x638BAB, null + 8 / + 0xC). Now only a list SHORTER than the scripts' count
  is replaced: by the next mod's list for the field that is long enough (ff7_mods_redirect_nth,
  src/mods/mods.cpp), else the field's own if long enough, else kept. Folded into the #91 edit's
  replacement in tools/ffnx_edit_android.py (a follow-up edit on its output makes #91 re-apply).
  Thor: the reporter-style save at nmkin_2 logs "the next mod's list (3 models, 1 below)" and plays.
- D-pad in the bottom screen's battle menu (maintainer report): target choice and lists moved the
  game's own cursor by the top screen's layout. Targets: the game keeps the hand in 0xDC3C94
  (0x6E5E3B moves it by screen direction, then copies it to 0xDC3C9C every frame; 0xDC3C98 is the
  other moving index). ff7_bm_filter_pad (called from ff7_platform_pad_state, real pad only) takes
  Up/Down and writes 0xDC3C94/98/9C to the next actor in the bottom list's order (enemies 4..9,
  then party, by 0xDC3C60). Writing 9C alone was undone next frame. Lists (Item/Magic/Summon/
  E.Skill/Limit): the entries that exist, 1 or 2 per row as CompanionView draws (nativeBattleMenu-
  Layout), steered with move_only G_LIST. Thor: Grunt A -> B -> C one press each, top hand and
  label follow; Item list Down/Up/Right as drawn. Command menu keeps the game's layout.
- Catch-up (#123): at normal speed with frame skipping on, a frame ending more than one period
  behind real time has the next one run undrawn (at most 3 in a row; stalls > 250 ms ignored).
  The period is never shorter than the measured screen refresh (GameActivity nativeDisplayHz): on
  the Thor at 60 Hz with 120 FPS chosen the first build skipped 450 of 600 frames.
- #121: ESUI prefixes item names with icon glyphs (0x77 items, 0x61 weapons, 0x75 armor, 0x76
  accessories, 0xB8 key items) that are accented letters in the game's font; 2.0.14's accent table
  showed them. A leading 0x60..0xBF byte followed by a capital/digit is dropped (ff7_text_utf8.h).
- #116: ff7_sfx_stop_channel_6 left sfx_state[5] "looped", so that id was skipped on channel 6
  until restart; cleared now, and a looped state with no sounding voice replays. Channel-6
  volume/speed are set after the play (they went to the previous voice).
- #115: a mod field script with the game's entities that lacks scripts the 2026 release has and adds
  none is a copy of the old PC script; lastmap only (grey tiles) is taken from the game. ESUI has
  364 such copies; the rest are kept (logged as a count).
- #120: Storage.probe (write / read back / delete 4 MB) before a move, and "Write test" in reports.
- #117 Launcher rotation (Settings > Display), #118 Quick Launch (Settings > Start), #119 home-screen
  shortcut per mod profile (Mods > Home shortcut...).

## 2026-12-07: 2.0.23 -- catch-up frame skipping no longer sticks (#124)
- 2.0.22's catch-up (#123) summed "time behind" over every frame. FFNx's limiter (ff7_limit_fps)
  waits a full period after each frame and never banks lost time, so dt never drops below the
  period and the sum could only grow (sleep overshoot alone gets it there in seconds): once over one
  period it skipped 3 frames of 4 until a stall over 250 ms -- 15 drawn FPS "everywhere", worse after
  battles (#124, a slower phone at 60 FPS). It also used base_rate(), which is 120 in the 120 FPS
  mode where the limiter runs menus, swirl and the world map at 60, so those always looked behind.
- Now only drawn frames are judged, against limiter_rate() (a copy of ff7_limit_fps's table, floored
  by the measured display refresh): two drawn frames in a row over 1.25 periods skip the next 1-3
  (by how slow the last one was), then the next drawn frame is judged again. A model of both rules
  (relative limiter + 0-0.3 ms overshoot): old 15.7 drawn FPS on a device that keeps up, new 59.5;
  menu in the 120 FPS mode old 14.9, new 59.5. Thor (60 Hz): 120 and 60 FPS modes, field and menu
  hold 60.0 with no skips after the first 10 s of loading.

## 2026-12-07: 2.0.24 -- bottom-screen battle commands keep their places
- Maintainer report: Barret (no Magic) had Defend in a different place from Cloud, because the
  bottom screen packed whatever commands a character had. Now the game's first column has fixed
  cells (Magic | Summon, Item | Defend), an empty one is drawn as a faint outline, and the rows for
  the other columns' commands are sized for the party member with the most (battle_menu.cpp sends
  "xmax"). Thor, Mako Reactor 1: Cloud (Limit, Magic, -, Item, Defend) and Barret (Attack, -, -,
  Item, Defend) have Item and Defend in the same places; Barret's Item opens his Item list.

## 2026-12-07: 2.0.25 -- target buttons sized for the action's side
- Maintainer request: when aiming, the side the action is for gets the big buttons. The game's
  targeting flags (0xDC3C84, the bottom screen's "tgt.flags") have 0x02 "hand starts on the
  enemies" for Attack and attack magic, not for Cure or Potion. That side's rows are up to 150 dp
  tall with larger names; the other side's are 60 dp but still there to pick. Thor, Mako Reactor 1:
  Thunder -> enemies big, party small; Potion -> party big, enemies small.

## 2026-12-07: 2.0.27 -- frames that are not drawn skip FFNx's CPU drawing work (#124)
- 2.0.26 on the #124 reporter's phone (Helio G99, power saving on, 60 FPS, heavy mods + Advanced
  lighting, GLES): "skipping did not win ... undrawn frames 16.7-23.9 ms, period 16.7 ms". An undrawn
  frame still did all of FFNx's CPU side of drawing: per-vertex normals (game lighting / Advanced
  lighting; animated battle models miss the normals cache every frame), copies of every vertex and
  index, uniforms, texture binds, view setup. Only the final submit was dropped.
- Now (ffnx_edit_android.py, #124 tuples): Renderer::draw returns right after the companion take
  (ffnx_frame_is_skipped), gl_draw_indexed_primitive binds no vertex/index data, and the two plain
  normals call sites in gl_draw_with/without_lighting only size the vector (kawai effects and the
  facial cache still compute normals). FF7_UNDRAWN_FULL=1 in env.txt turns the early outs off.
- New log line every 10 s when frames were skipped: "frame work (no waits): drawn X ms, not drawn
  Y ms" (from the end of the limiter's wait to the next show).
- Thor, Mako Reactor 1 battle (test-mb-mr2), 120 FPS, game lighting + Advanced lighting, 2x speed
  (every other frame undrawn): undrawn 1.0 ms with FF7_UNDRAWN_FULL=1, 0.2-0.3 ms without (drawn
  1.3-1.5 ms in both). Drawn frames look right (models, lighting, shadows, HUD).

## 2026-12-08: 2.0.28 -- RetroArch shader presets on the OpenGL ES renderer (#125)
- librashader 0.12.1 already has an OpenGL ES path in its GL runtime (ES 3.0/3.1/3.2 GLSL from the
  context's version, GL_EXT_sRGB_write_control, no primitive restart, ClampToBorder -> ClampToEdge).
  tools/build_librashader.sh now builds runtime-vulkan + runtime-opengl into the one librashader.so.
- patches/bgfx/0011: at ff7_slang_view (the empty view FFNx's renderFrame touches after the post
  pass; ffnx_edit_android.py now opens it for OpenGLES too) the GL renderer calls
  ff7_slang_record_gl with the frame texture's GL name/format/size and m_msaaBackBufferFbo.
- slang.cpp record_gl: chain from libra_gl_filter_chain_create (loader: libGLESv3.so dlsym, then
  eglGetProcAddress; glsl_version 0 = from the context; no DSA), output into an immutable RGBA8
  texture the picture's size, glBlitFramebuffer onto the picture's rectangle (bottom-up y). A new
  EGL context (eglGetCurrentContext changed) rebuilds the chain from settings.txt; the old chain is
  dropped, not freed.
- Two GL traps: (1) bgfx's render-target textures are glTexImage2D with 1 level and the default
  MAX_LEVEL 1000, and librashader's samplers always use a *_MIPMAP_* min filter, so on ES the input
  is incomplete and samples black (FF9's attempt hit exactly this). BASE/MAX_LEVEL are set to 0 on
  the input each frame. (2) librashader's EnterFixedFunctionState only restores enable flags; bgfx
  caches bindings across views and frames, so record_gl saves/restores FBOs, program, VAO, buffers
  (incl. indexed UBOs 0-7), texture + sampler on units 0-15, viewport, scissor, masks, pixel store.
- Thor (GLES, renderer_backend 1), Mako Reactor 1 battle: crt-geom and crt-royale draw, upright,
  60 FPS, status "on". Vulkan with crt-geom unchanged.

## 2026-12-08: 2.0.29 -- Mods folder (#120); battle HP drops on impact
- #120 (Retroid Pocket 4 Pro: the SD card takes mod downloads but the game import/build fails
  there): Settings > Storage > Mods folder keeps mods/, profiles/ and downloads/ in a folder of
  their own (All files access), e.g. on the SD card while the game stays internal. Storage.modsRoot
  is used by ModLibrary/ModCatalog/ModDownloader/DownloadQueue/Reports/GameInstall; the game
  gets FF7_MODS_DIR (profile.xml, hext_status.txt) and FF7_FILES_DIR (game/, modanims.bin,
  modcache) from Storage.exportEnv. Moving copies first and deletes the old copy only after the
  whole copy succeeded. Started by the 23:13Z hourly run (saved as 3b03a49), finished here.
  Thor: a test folder outside the app's own with one mod: launcher "Mods: 1 of 1", game
  "[mods] 1 mod(s), 585 game paths replaced", new game runs. A save state made with another mod
  set crashed after "State loaded (made by another build)": the known states-vs-mods limit, not
  the folder.
- HP at impact (user request: "health bars aren't spoiling"): the companion snapshot's battle HP
  (top-screen BattleHud, bottom screen) came from battle_actor_vars.currentHP, which drops when
  the action starts. Now ff7_battle_hp_at_impact (rumble.cpp): the shown HP (0x9A8B14 records)
  less the damage of numbers already up (rumble's credits), never below currentHP; heals as the
  shown HP. rumble.cpp's bookkeeping now runs with rumble off too (only the vibration is gated).
  Thor, rumble off, Mako Reactor 1: the "38" number on Grunt A at 6.0 s, its bar drops at 6.1 s
  (HUD polls every 66 ms); Cloud 98 -> 94 with the Sweeper's shot.

## 2026-12-08: 2.0.30 -- bottom-screen commands laid out as the game's menu; "Always the full view"
- Reddit (on 2.0.21): with the stick/D-pad the game's cursor moves in the game's order, which did
  not match the bottom screen (Attack across the top, then Magic|Summon, Item|Defend, two per row).
  drawCommands now draws the game's grid: column c, row r (cmds' c = slot/4, r = slot%4), as
  many columns as the party member with the most (xmax), empty places outlined; Change row as a
  tall button on the left (the game's Left past column 0) and Defend on the right (Right past
  the last column); Back and More/Close below.
- Settings > Display > Battle menu "Always the full view" (battle_menu_full): bmMore starts true in
  each battle (header, tabs, enemy tiles, party, touch deck around the commands); Close still closes.
- Thor, Mako Reactor 1 (Cloud, Limit ready): from Change, Right -> Limit, Down -> Magic, Down ->
  Item (the empty Summon place skipped, as the game does), Right -> Defend, the bottom screen's
  gold outline on each. Full view on: the battle opens with the full layout.

## 2026-12-09: 2.0.36 -- the field before Bizarro Sephiroth with New Threat (#115)
- Cause of the grey tiles: lastmap's "disp" entity starts the field with background layers (params) 3
  and 4 on; layer 3 is 187 half-transparent tiles. The 2026 release's AD3 script 3 begins with a
  request of disp script 1 (3 and 4 off, 5 state 1 on) that scripts made from the older PC release
  lack (they request it later). Nothing else in the field turns 3 or 4 on.
- Fix (src/mods/mods.cpp fix_lastmap_scripts): a mod's lastmap.chunk.1 whose disp script 0 is only
  BGCLR/BGON/BGOFF gets "on 3/0" and "on 4/0" rewritten to "on 5/1" (4 bytes, same length), served
  from <files>/modfix. Replaces 2.0.22's rule (ESUI's copy dropped for the game's own; New Threat's
  kept, so still grey). ESUI's own script with its boxes and portraits is used again. The scan of every mod's
  field scripts at start is gone with it.
- Thor, a reporter's save at the field, Vulkan: New Threat's script (ESUI's copy for NT, run on its own,
  its extra model left out) grey on 2.0.35, clean on 2.0.36; ESUI with Field Icons on clean. Not run:
  the whole New Threat 2.0 mod, and its added scene after the fight.
- Testing note: starting with another mods/profile.xml also rewrites profiles/<active>.xml; back up both.

## 2026-12-09: 2.0.37 -- state loads after a language change (#133), panel font (#130), shortcut cache clear (#131), Sharpen (#132), replayed sounds (#116)
- #133 crash on the first sound after a state load: the state was saved in English, the game then set to
  French. FFNx's language patches register 4 more host functions and use 0x840 bytes more guest heap before
  DirectInput/DirectSound, so the COM vtables have other shim numbers AND sit elsewhere: pairing by place
  (#74) found nothing and Stop/Lock reached other methods with other argument counts. States now record
  every shim's name (R_SHIMS); older states: a run of consecutive numbers as long as an interface has methods
  is that interface's vtable. ff7_dsound's cached buffer vtable is taken from the state's own buffers.
  Thor: an English no-mods state loaded in French crashed on 2.0.36 (IDirectSoundBuffer::Lock), fine on
  2.0.37 (67 renumbered); French state in English too. Needs no sound mod: those bypass DirectSound.
- #133's missing regular save is NOT explained: with an empty save folder, in French, a save is written and
  Continue is there after a restart. Continue greyed = no save file found.
- Known, not new: a state saved without ESUI crashes when loaded with it (ESUI's code lives in the exe's
  data range, which the state overwrites).
- #130: usfont_*_00 is the grey palette, _14 the white one; a smoothed "j" reaches into the "i" cell's last
  column, which made "i" as wide as the cell (GameFont.dropOverhang).
- #131: a profile shortcut pressed Play from onCreate, before the first onResume, which took modcache_used
  for a game that had ended. Thor: launched with the shortcut's intent, cleared once, after the game closed.
- #132: contrast-adaptive sharpening in the post shaders, FFNx.toml sharpen 0..10 (FSHDRFlags.w = CRT bits
  + 4 * level). Same result with Vulkan and OpenGL ES. Not with the styled CRT filters.
- #116 (found in code, not reproduced): a sound replayed on its channel while sounding shared its decoder with
  the old voice; both cut short, and the old voice never counted as ended. The old voice is stopped first.
  ff7.log says "[audio] N sounds playing at once" from 40 up.

## 2026-12-09: 2.0.38 -- sounds cut off until a restart (#116, the cause), Sharpen and CRT with shader mods (#132)
- #116: the game streams a single effect over 0x20000 bytes (play_sfx_effects 0x745606; a Cait Sith critical,
  id 34, some enemy attacks, id 73) and starts an 80 ms timer (0x746404, callback 0x74647F, handle 0xDE65B0).
  The callback calls 0x746451 to kill the timer when no stream is left. With a sound mod FFNx replaces 0x746451
  (ff7_sfx_stop_channel_6: stop channel 6, kill the timer), but its timeKillEvent was win32_compat.cpp's, which
  had a timer table of its own: the game's timer ran on and stopped channel 6 every 80 ms until the game closed.
  The swirl (id 43) and the summons are on channel 6. ff7.log of the #116 reports has "timeSetEvent(80 ms, cb
  0x0074647F, periodic) -> 2". timeKillEvent now goes to the game's table (ff7_winmm.c, logged); called from the
  timer itself, a sound that ends by itself may finish, and the timer is killed even if its handle is lost (a
  state saved while it ran on).
- Thor, same save and steps, Cosmo Memory, trace_sfx: 2.0.37: stopped every 4-5 frames after the first streamed
  sound, Bahamut's layers cut after 0-5 frames. 2.0.38: timeKillEvent(2), Odin's layers and the next swirl whole.
  To reproduce: a mod folder with kernel/KERNEL.BIN whose weapons' hit sounds (+0x24, +0x25) are 34, then Attack.
- #132: PSX Battle Shadows ships all of FFNx's shaders, the post ones too, which have no Sharpen or CRT filter.
  With either on, shaders/FFNx.post.* are ours (ff7_mods_keep_post_shaders); off, the mod's as before. Thor, both
  renderers, with a mod of old post shaders.
- Testing with a late save: the Thor is signed in to RetroAchievements and Steam. Make directories named
  achievements/ra-pending.txt and steam/pending.txt first (nothing can be queued or sent), remove them after.

## 2026-12-09: 2.0.39 -- RetroAchievements unlocks survive an expired sign-in (found by the FF9 port)
- sync() took every refusal as final, so with an expired token each unlock was dropped. RA answers a bad token with
  HTTP 401 {"Status":401,"Code":"invalid_credentials"} (checked live). Now 401/credential/token refusals keep the
  unlocks and write retroachievements.expired (app-private); no more requests while playing until prepare() gets
  through or the player signs in. 429 and 5xx keep them too. Only a refusal of the achievement itself drops it.
- ra-owner.txt names the account the waiting unlocks belong to. Another account signing in puts them aside
  (ra-waiting-NAME.txt); they come back with their own account.
- prepare() gets the set first, then sends, then asks for the unlocks; a refused startsession no longer empties
  ra-unlocks.txt. runnable() matches case-insensitively (0xh1234, i:).
- Tested on the PC: the class compiled with stubs against a local HTTP server (expired, busy, account switch and
  back, unknown achievement). Thor: the real sign-in, 109 of 207, game starts.

## 2026-12-16: 2.0.47 -- a mod's patch in a switch's jump table (#140)
- New Threat 1.5 stopped at the Yuffie fight after the Nibelheim flashback: "ITAIL to unlifted VA 0x00913E20 from
  func 0x0061E78C". Its hext points entry 8 (0x61EC7F) of the jump table in the field opcode SPECIAL (0x61E78C,
  sub-opcode 0xFD SPCNM, unused by the game's normal fields) at its own code at 0x913E20.
- tools/gen_extents.py only recorded instructions, so a jump table (which sits after the code) belonged to the
  nearest entry below: 0x61EC5B was switched to the interpreter, and the lifted 0x61E78C met an unknown target. Now
  the 3522 (function, table) pairs of 498 tables are ranges too, to the next instruction or table, and at least as
  long as the switch has distinct targets (18 tables hold a stray catalog "function"). Of New Threat's 129 code
  writes this changes the owner of 3: 0x61EC7F, and 0x5DD6DA/0x5DD6DE (a table of 0x5DC880, interpreted anyway).
- Thor, a test mod of the same shape (entry 0x61EC7F -> code at 0x913E20 that sets gil to 123456 and jumps back to
  0x61EC0D; two WAITs of md1stin made SPECIAL 0xFD): 2.0.46 stops with the reporter's exact message (same eax-edx),
  2.0.47 plays on and the menu shows 123456 gil. New Threat itself was not run.
- gen_extents.py is part of the lift, so this update asks to "Build for this device": 165 s on the Thor, 522 MB of
  523 MB of C taken from the earlier build.

## 2026-12-16: 2.0.48 -- a battle's clock left held (#108)
- #108's save state (a frozen battle, 60 FPS, Junon area): 0xBFCDF0 = 0x58 and bit 0 of 0xBF2E08 set. Scripts hold
  the ATB that way: animation opcode 0xBF and camera opcode 0xD7 write the byte, 0x4254E8 makes the bit, 0x4372B0
  then stops the battle's clock (0x4324B6). Only camera script 88 (0x900D60, formations 925 and 927 of the original:
  the end of the final battle) writes 0x58; it clears it at its end, some 15 s later. The reporter's FFNx.log has a
  battle (924, New Threat) left for the title screen 86 frames in. Battle set-up (0x42A72D) does not clear either, so
  every later battle of the session is frozen; closing the app cured it. PC would do the same after a soft reset.
- boosters.cpp hooks the set-up's call (0x429B90 -> 0x42A72D) and clears both, with a "[battle] ..." line in ff7.log.
- Thor, a test hext that gives the first battle (camera 95) that flight: soft reset during it, load a save, random
  battle. 2.0.47: 88 / 1, the gauges never move. 2.0.48: 0 / 0, the gauges fill and the turns come.
- A state saved in such a frozen battle stays frozen (it holds the bit).
- Switch fork: where a mod changed that call, the mod's stays and the clock is let go outside battles (field, world map,
  title; one line at the start says so). Upstream leaves it held there. `run_headless_mac.sh --m3 worldmap_clock`.

## 2026-12-16: 2.0.53 -- enemies above 65535 HP (#142), Neo Bahamut's ground (#144)
- #142: the shown HP (0x9A8B14 + 0x44 i, +0x38) has 16 bits: 88000 read 22464 (Emerald and Ruby Weapon too). shown_hp() in
  rumble.cpp takes the value with those bits nearest above the battle context's HP (damage waiting for its number), or up to
  9999 below it (a heal). In the Switch fork, which has no second screen, only the rumble reads it: a hit on such an enemy
  was felt late or not at all.
- #144: FFNx 1e9814d1 (the battle swirl, in 1.25.0 and later) clamps every copy of the screen (bIsFBTexture) at its edges.
  Neo Bahamut copies the floor ("[Neo] begin scan ground", 0x48E3F6) and repeats it over the rising rock: clamped, streaks.
  Clamped only in MODE_SWIRL now (an ffnx_edit_android.py edit). Worth reporting upstream.
- Thor: the summon before (OpenGL ES and Vulkan) and after (OpenGL ES) from one save state; the swirl unchanged.
- Seen, not touched: the middle of Neo Bahamut's rock is missing for about a second as the camera draws back (geometry).

## 2026-12-21: 2.0.64 -- the camera after loading a battle
- A state saved in battle, loaded in a session that had not started that battle: FFNx's Camera::initialCameraPos (host memory,
  set at battle start) was zero, so the camera stood at the arena's origin, at the enemies' feet. Hook "ffnx-battle-camera": after
  a load in battle, setupInitialCamera() from the state's own formation camera; isNewCameraFunction is saved. Not in older notes:
  every battle state resumed in a fresh session did this.
- Only with FFNx's free camera (enable_analogue_controls, on in the launcher's settings). `run_headless_mac.sh --m3 worldmap_camera`.

## 2026-12-21: 2.0.65 -- only learned Limits
- The battle record's Limit list (rec +0xAC) holds every Limit of the member's level, learned or not: Barret at the start showed Mindblow.
  battle_menu.cpp asks the savemap (character +0x22, three bits a level). The byte after the list (+0xB2) is not their number.
- Switch fork: no second screen draws that list; auto battle (2.0.72 below) chooses from it. tests/nx/test_battle_menu.py.

## 2026-12-22: 2.0.68 -- the ice floes with the stick (#154)
- "Will only jump left", "literally jumps backwards" (hyou5_2, on the way to the Safety Bit). The script reads Cloud's facing (GETDIR) and compares it with
  exactly 0, 128 and 64; everything else is the last branch, left. The D-pad gives those values, the stick any angle: 4154 of 5796 angle and
  floe pairs jumped another way than faced (a run of the script on the PC), none now. The first reply on the issue (held buttons) was wrong.
- GETDIR's call to set_bank_value (+0x60) goes through ff7_opcode_GETDIR_set_bank_value: in hyou5_2, and games_1 (a machine that wants exactly
  64), the nearest quarter turn. The only fields that compare the player's facing with exact numbers.
- A floe that refuses a jump is the puzzle: each jump raises or sinks the floes around (bank 5, 7..31), and a sunken one can't be jumped to.
- Thor, a pack save moved to the floes: 2.0.67 faced right and jumped left; 2.0.68 off-axis stick, all four ways right; the D-pad as before.

## 2.0.72: auto battle (#161)
- Auto battle = command 7 (ff7_booster_auto). battle_menu.cpp auto_tick() sets the touch battle menu's own goals,
  so it is the game's menu that is steered: the first command (Attack or its replacement; Limit when the gauge is full, then the last
  learned one), an enemy as the target, OK for the reels. It waits 3 s after the player's last button or stick move (ff7_bm_player_input), and
  leaves a list the player opened alone (g_auto_own). Not kept between starts.
- Upstream on the Thor: attacks, Braver, Tifa's reels, Meteorain, Vincent's Limit, the player's D-pad first. Not tried: Cait Sith's slots.
- Switch fork: in the quick menu (docs/NX_NOTES.md, "Auto battle").

## 2.0.74: a save with the wrong disc (#163)
- Crash at the end of the rocket's countdown in Cid's flashback, on Windows too: the save says disc 3 (savemap +0xEA4) at story moment 538. PMVIE's
  numbers from 0x14 up index the current disc's list (0x40ADB0; 34, 41 and 10 movies) unchecked: rcktfail, 0x2D on disc 1, reads 0x5A past disc 3's.
- boosters.cpp field_movie_hook (the call at 0x40B308) puts the disc right from the story moment before a movie: below 664 disc 1, 700-1599 disc 2,
  1999 disc 3; in between only when the movie isn't on the save's disc. Not in the developers' rooms (blackbg3, blackbg7: they pick a disc themselves).
  It logs "[movies] ... the save says disc N". How the save got disc 3 isn't known (only DSKCG in the disc-change screens writes it, or an editor).
- Test save for a scene in blackbgb: field 103 and bank 3's var 0x83 bit 2 plays rcktfail at once. Thor: 2.0.72 crashes the same way, 2.0.74 plays on.
