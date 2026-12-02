// test_guest_static.cpp - FFNx's guest-static block is lazy and inside the guest window (B3).
// A namespace-scope static allocates it before main, before anything has initialised the window.
#include "guest_mem.h"
#include <cstdint>
#include <cstdio>
#include <cstddef>

void *ffnx_guest_static_alloc(size_t n, size_t align);
extern "C" uint32_t ffnx_guest_static_base(void);

namespace { void *g_early = ffnx_guest_static_alloc(64, 16); }   // runs before main

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

int main() {
    // static_block_before_init
    CHECK(g_early != nullptr);
    CHECK(guest_mem_in_window(g_early));
    CHECK(H2G(g_early) == 0x6B000000u);
    CHECK(ffnx_guest_static_base() == 0x6B000000u);
    CHECK(guest_mem_committed(0x6B000000u, 0x6B010000u));
    CHECK(guest_mem_window_size() == GUEST_WINDOW_SIZE);
    // the block is usable, zeroed, and later allocations follow it
    unsigned char *p = static_cast<unsigned char *>(g_early);
    for (int i = 0; i < 64; i++) CHECK(p[i] == 0);
    p[63] = 0xAB;
    void *b = ffnx_guest_static_alloc(4, 4);
    CHECK(H2G(b) == 0x6B000000u + 64);
    void *last = ffnx_guest_static_alloc(0x10000 - 64 - 4 - 4, 4);   // fills the page range to the end
    CHECK(guest_mem_in_window(last));
    // the init was idempotent: a caller asking again for the same size changes nothing
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE, 0) == 0);
    CHECK(H2G(g_early) == 0x6B000000u);
    if (g_fail) { std::fprintf(stderr, "test_guest_static: %d FAILED\n", g_fail); return 1; }
    std::printf("test_guest_static: ok (base 0x%llx)\n", (unsigned long long)(uintptr_t)g_mem_base);
    return 0;
}
