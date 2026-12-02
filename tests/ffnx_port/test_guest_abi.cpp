// test_guest_abi.cpp - guest_abi.h classifies by type, not by numeric value (blockers B1, B2).
// Host test, base mode: built and run at three guest bases by tools/test_ffnx_abi.sh.
#include "abi_stubs.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

using namespace guest;
using fn_t = void (*)(int);
static void real_fn(int) {}

// B1: get_arg of a function-pointer type used to fail to compile (static_cast void* -> T*), and
// would have G2H'd the VA. It returns the VA as the pointer's value.
static void fnptr_get_arg_compiles() {
    CHECK(guest_mem_commit(0x1000, 0x3000) == 0);
    g_esp = 0x2000;
    MEM32(g_esp + 4) = 0x00401000u;
    uint32_t off = 4;
    void (*f)() = get_arg<void (*)()>(off);
    CHECK(reinterpret_cast<uintptr_t>(f) == 0x00401000u);
    CHECK(off == 8);
    CHECK(ptr_of_raw<void()>(0x00401000u) == reinterpret_cast<void (*)()>(uintptr_t(0x00401000u)));
    CHECK(ptr_of<void(int)>(0) == nullptr);
}

// B2: a host function pointer is a thunk whatever its numeric value. It is never called.
static void host_fn_below_4g_is_thunk() {
    fn_t fake = reinterpret_cast<fn_t>(uintptr_t(0x00001000u));
    gfn<void(int)> g;
    g = fake;
    CHECK(g.va() != 0x00001000u);
    CHECK(g.va() >= 0x7F000000u);   // the stub's synthetic shim VA
    CHECK(host_pool<void(int)>::used == 1);
    CHECK(host_pool<void(int)>::fns[0] == fake);
    uint32_t words[2] = { 0, 0 }, *w = words;
    put_arg(w, fake);
    CHECK(w == words + 1);
    CHECK(words[0] == g.va());                          // the same thunk, not 0x1000
    CHECK(host_pool<void(int)>::used == 1);
    gfn<void(int)> c(fake);                             // construction goes the same way
    CHECK(c.va() == g.va());
    // a real function: also a thunk
    gfn<void(int)> r;
    r = &real_fn;
    CHECK(r.va() >= 0x7F000000u && r.va() != g.va());
    CHECK(host_pool<void(int)>::used == 2);
}

// An integer is a guest VA, whatever it points at.
static void int_is_guest_va() {
    gfn<void(int)> g;
    g = 0x0040'1000u;
    CHECK(g.va() == 0x0040'1000u);
    gfn<void(int)> h(0x0040'2000u);
    CHECK(h.va() == 0x0040'2000u);
    gfn<void(int)> k;
    k = uintptr_t(0x0040'3000u);
    CHECK(k.va() == 0x0040'3000u);
    gptr<int> p(0x0040'1000u);
    CHECK(p.va() == 0x0040'1000u);
}

// is_guest_ptr in base mode is window membership only.
static void is_guest_ptr_is_window() {
    CHECK(!is_guest_ptr(reinterpret_cast<const void *>(uintptr_t(0x1000))));   // below 4 GB, outside
    CHECK(!is_guest_ptr(reinterpret_cast<const void *>(&real_fn)));
    CHECK(is_guest_ptr(G2H(0x2000)));
    CHECK(va_of(G2H(0x2000)) == 0x2000u);
}

int main() {
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) != 0) { std::fprintf(stderr, "FAIL guest_mem_init\n"); return 1; }
    fnptr_get_arg_compiles();
    host_fn_below_4g_is_thunk();
    int_is_guest_va();
    is_guest_ptr_is_window();
    if (g_fail) { std::fprintf(stderr, "test_guest_abi: %d FAILED\n", g_fail); return 1; }
    std::printf("test_guest_abi: ok (base 0x%llx)\n", (unsigned long long)(uintptr_t)g_mem_base);
    return 0;
}
