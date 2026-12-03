// test_guest_abi.cpp - guest_abi.h classifies by type, not by numeric value (blockers B1, B2).
// Host test, base mode: built and run at three guest bases by tools/test_ffnx_abi.sh.
#include "abi_stubs.h"
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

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

// Runs f in a forked child: true if it died of fatal()'s abort. The child's stderr is dropped.
template <typename F> static bool dies(F f) {
    pid_t pid = fork();
    if (pid == 0) { freopen("/dev/null", "w", stderr); f(); _exit(0); }
    int st = 0; waitpid(pid, &st, 0);
    return WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT;
}

// B2: a function pointer holding a guest VA (FFNx's externals casts) is not host code: fatal,
// through every route. 0x1000 is below 4 GB and outside the host code range.
static void fake_fn_is_fatal() {
    fn_t fake = reinterpret_cast<fn_t>(uintptr_t(0x00001000u));
    using vfn_t = void (*)(int, ...);
    vfn_t vfake = reinterpret_cast<vfn_t>(uintptr_t(0x00001000u));
    CHECK(dies([&] { gfn<void(int)> g; g = fake; }));
    CHECK(dies([&] { gfn<void(int)> g(fake); }));
    CHECK(dies([&] { gfn_stdcall<void(int)> g; g = fake; }));
    CHECK(dies([&] { gfn_thiscall<void(int)> g; g = fake; }));
    CHECK(dies([&] { gfn<void(int, ...)> g; g = vfake; }));
    CHECK(dies([&] { uint32_t words[2], *w = words; put_arg(w, fake); }));
    // a real host function through the stdcall / variadic routes is fatal too (no thunk pool)
    CHECK(dies([&] { gfn_stdcall<void(int)> g; g = &real_fn; }));
    // null is fine everywhere
    gfn<void(int)> n; n = static_cast<fn_t>(nullptr);
    CHECK(n.va() == 0);
    uint32_t z[1] = { 7 }, *w = z;
    put_arg(w, static_cast<fn_t>(nullptr));
    CHECK(z[0] == 0);
    CHECK(host_pool<void(int)>::used == 0);   // nothing above made a thunk
}

// The same value, declared to be host code by the test hook: a thunk. Never called.
static void hooked_fake_is_thunk() {
    fn_t fake = reinterpret_cast<fn_t>(uintptr_t(0x00001000u));
    guest_abi_test_set_host_code_range(0x1000, 0x2000);
    CHECK(host_code_contains(reinterpret_cast<const void *>(fake)));
    gfn<void(int)> g;
    g = fake;
    CHECK(g.va() != 0x00001000u);
    CHECK(g.va() >= 0x7F000000u);   // the stub's synthetic shim VA
    CHECK(host_pool<void(int)>::used == 1);
    CHECK(host_pool<void(int)>::fns[0] == fake);
    uint32_t words[2] = { 0, 0 }, *w = words;
    put_arg(w, fake);
    CHECK(w == words + 1);
    CHECK(words[0] == g.va());
    CHECK(host_pool<void(int)>::used == 1);
    guest_abi_test_set_host_code_range(0, 0);
    CHECK(!host_code_contains(reinterpret_cast<const void *>(fake)));
}

// A real host function (above 4 GB on the Mac): a thunk.
static void real_host_fn_is_thunk() {
    CHECK(reinterpret_cast<uintptr_t>(&real_fn) > 0xFFFFFFFFu);
    gfn<void(int)> r;
    r = &real_fn;
    CHECK(r.va() >= 0x7F000000u);
    uint32_t words[1], *w = words;
    put_arg(w, &real_fn);
    CHECK(words[0] == r.va());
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

// gva_ptr<T>: a guest VA as a host T*, exactly G2H (0 stays nullptr; base mode adds the window).
static void gva_ptr_is_g2h() {
    CHECK(gva_ptr<int>(0) == nullptr);
    CHECK(gva_ptr<const char>(0) == nullptr);
    CHECK(gva_ptr<int>(0x2000) == static_cast<int *>(G2H(0x2000)));
    CHECK(gva_ptr<uint8_t>(0x00401000u) == static_cast<uint8_t *>(G2H(0x00401000u)));
    CHECK(gva_ptr<uint16_t>(0x7FFFFFF0u) == static_cast<uint16_t *>(G2H(0x7FFFFFF0u)));
    // base mode: the host address is the window's, not the VA, and it maps back
    CHECK(reinterpret_cast<uintptr_t>(gva_ptr<int>(0x2000)) != 0x2000u);   // host-only: comparing addresses
    CHECK(is_guest_ptr(gva_ptr<int>(0x2000)));
    CHECK(H2G(gva_ptr<int>(0x2000)) == 0x2000u);
}

// A host NULL is guest 0 for every pointer kind (the struct/scalar out-param branch and the char * branch used to memcpy /
// strnlen it: the first field of the Noop headless run crashed in _load_texture(1, PT_S2D, struc_3, 0, ...)).
struct null_probe { int a, b; };
// the guest heap is not under test: a bump allocator inside the committed guest window (see guest_mem_commit above)
static uint8_t *s_heap;
void *guest_malloc(size_t n) { void *p = s_heap; s_heap += (n + 15) & ~size_t(15); return p; }
void *guest_calloc(size_t c, size_t n) { void *p = guest_malloc(c * n); std::memset(p, 0, c * n); return p; }
void guest_free(void *) {}
static void null_pointers_are_guest_zero() {
    CHECK(guest_mem_commit(0x4000, 0x8000) == 0);
    s_heap = static_cast<uint8_t *>(G2H(0x4000));
    const size_t before = bounces().size();
    uint32_t words[5] = { 7, 7, 7, 7, 7 }, *w = words;
    put_arg(w, static_cast<null_probe *>(nullptr));         // struct: bounce_in branch
    put_arg(w, static_cast<int *>(nullptr));                // scalar out-parameter
    put_arg(w, static_cast<char *>(nullptr));               // name buffer: bounce_str branch
    put_arg(w, static_cast<const null_probe *>(nullptr));   // const struct
    put_arg(w, static_cast<void *>(nullptr));
    CHECK(w == words + 5);
    for (uint32_t v : words) CHECK(v == 0);
    CHECK(bounces().size() == before);                      // no bounce buffer: nothing copied from or back through NULL
    {
        bounce_scope sc;                                    // and a scope over such arguments has nothing to copy back
        uint32_t x[1], *p = x;
        put_arg(p, static_cast<char *>(nullptr));
        CHECK(x[0] == 0);
    }
    // a non-null host struct still bounces
    null_probe real{1, 2};
    {
        bounce_scope sc;
        uint32_t x[1], *p = x;
        put_arg(p, &real);
        CHECK(x[0] != 0 && bounces().size() == before + 1);
    }
    CHECK(bounces().size() == before);
}

// F.1: guest::va_of_untyped (patch.h's guest_va_of(void *)): a value below 4 GB is already a guest VA, a host
// pointer inside the guest window converts with H2G, and a host pointer outside the window is refused (H2G's
// assert / guest::fatal), never truncated to 32 bits.
static void va_of_untyped_range() {
    CHECK(va_of_untyped(nullptr) == 0);
    CHECK(va_of_untyped(reinterpret_cast<void *>(uintptr_t(0x00401000u))) == 0x00401000u);
#ifndef RECOMP_FLAT_MEMORY
    CHECK(guest_mem_commit(0x1000, 0x3000) == 0);
    CHECK(va_of_untyped(gva_ptr<int>(0x2000)) == 0x2000u);
    int on_stack = 0;
    CHECK(dies([&] { (void)va_of_untyped(&on_stack); }));
    static int in_data;
    CHECK(dies([&] { (void)va_of_untyped(&in_data); }));
#endif
}

int main() {
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) != 0) { std::fprintf(stderr, "FAIL guest_mem_init\n"); return 1; }
    fnptr_get_arg_compiles();
    fake_fn_is_fatal();
    hooked_fake_is_thunk();
    real_host_fn_is_thunk();
    int_is_guest_va();
    is_guest_ptr_is_window();
    gva_ptr_is_g2h();
    null_pointers_are_guest_zero();
    va_of_untyped_range();
    if (g_fail) { std::fprintf(stderr, "test_guest_abi: %d FAILED\n", g_fail); return 1; }
    std::printf("test_guest_abi: ok (base 0x%llx)\n", (unsigned long long)(uintptr_t)g_mem_base);
    return 0;
}
