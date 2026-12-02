// abi_stubs.h - the symbols guest_abi.h expects from the rest of the port, for the host tests.
// Include in exactly one translation unit per test binary, after guest_abi.h.
#pragma once
#include "guest_abi.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" {
uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp;
double g_st[8];
int g_fp_top;
recomp_func_t recomp_lookup(uint32_t) { return nullptr; }
recomp_func_t recomp_lookup_import(uint32_t) { return nullptr; }
void mach_enter(void) {}
void mach_leave(void) {}
// Registration hands out sequential synthetic VAs, as win32hle does.
static uint32_t s_next_shim = 0x7F000000u;
int win32hle_register(const win32hle_shim *s) { for (; s->name; s++) s_next_shim += 16; return 0; }
uint32_t hle_resolve(const char *) { return s_next_shim; }
}
// The stable-VA table (src/ffnx_port/shim_ids.cpp) is not under test: 0 = "use the sequential VA".
uint32_t guest::stable_shim_va(const char *, void *, recomp_func_t, uint32_t) { return 0; }
bool guest::stable_shim_pool(const char *, uint32_t (*)(void *, uint32_t)) { return true; }
