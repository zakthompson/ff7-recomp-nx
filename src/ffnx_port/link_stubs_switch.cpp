// link_stubs_switch.cpp - link_stubs.cpp's named stops whose symbol differs with GCC/libstdc++ (the Switch's
// devkitA64; cmake/ffnx.cmake: NINTENDO_SWITCH only). link_stubs.cpp is generated from the Android (clang, libc++)
// link census; libstdc++'s std::string carries the [abi:cxx11] tag, so FF8-only functions returning one mangle
// differently and need their own stops. Same pattern: an asm label, a stop that names the function.
#include <cstdio>
#include <cstdlib>

[[noreturn]] static void ffnx_left_out(const char *what) {
    std::fprintf(stderr, "[ffnx] STOP: called %s, which is not in this build\n", what);
    std::abort();
}

extern "C" void ffnx_stub_switch_fn_0(void) __asm__("_Z15ff8_decode_textB5cxx11PKc");
extern "C" void ffnx_stub_switch_fn_0(void) { ffnx_left_out("ff8_decode_text[abi:cxx11](char const*)"); }
