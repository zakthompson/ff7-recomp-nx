// link_stubs_macos.cpp - link_stubs.cpp's named stops whose symbol differs on macOS (cmake/
// ffnx.cmake: Apple only). link_stubs.cpp is generated from the Android link census, where
// int64_t is `long`; on macOS it is `long long`, so these FF8-only functions mangle differently
// and need their own stops. Same pattern: an asm label (Mach-O's leading _ included), a stop
// that names the function.
#include <cstdio>
#include <cstdlib>

[[noreturn]] static void ffnx_left_out(const char *what) {
    std::fprintf(stderr, "[ffnx] STOP: called %s, which is not in this build\n", what);
    std::abort();
}

extern "C" void ffnx_stub_macos_fn_0(void) __asm__("__Z12ff8_zzz_seekPvxi");
extern "C" void ffnx_stub_macos_fn_0(void) { ffnx_left_out("ff8_zzz_seek(void*, long long, int)"); }
extern "C" void ffnx_stub_macos_fn_1(void) __asm__("__Z13ff8_bink_seekPvxi");
extern "C" void ffnx_stub_macos_fn_1(void) { ffnx_left_out("ff8_bink_seek(void*, long long, int)"); }
