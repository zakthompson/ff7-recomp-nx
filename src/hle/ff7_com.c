/*
 * ff7_com.c - guest-visible COM objects backed by host shims. See ff7_com.h.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "guest_alloc.h"
#include "ff7_com.h"

/* The interfaces whose vtables were made or registered (#133, upstream 3c8ea04): a save state recognises its COM vtables
 * by them. Plain file statics: constant-initialised, nothing to destroy at exit. */
#define MAX_INTERFACES 32
static struct { const ff7_com_method *m; int n; } g_iface[MAX_INTERFACES];
static int g_ifaces;

static uint32_t method_va(const ff7_com_method *m) {
    uint32_t va;
    if (!m->fn) return hle_resolve_or_stub(m->name);    /* stops naming the method if called */
    va = hle_resolve(m->name);
    if (!va) {
        win32hle_shim one[2] = { { m->name, m->fn }, { NULL, NULL } };
        win32hle_register(one);
        va = hle_resolve(m->name);
    }
    return va;
}

void ff7_com_register(const ff7_com_method *methods, int count) {
    for (int i = 0; i < g_ifaces; i++) if (g_iface[i].m == methods) return;
    if (g_ifaces < MAX_INTERFACES) { g_iface[g_ifaces].m = methods; g_iface[g_ifaces++].n = count; }
    for (int i = 0; i < count; i++) method_va(&methods[i]);
}

const ff7_com_method *ff7_com_interface(int i, int *count) {
    if (i < 0 || i >= g_ifaces) return NULL;
    *count = g_iface[i].n;
    return g_iface[i].m;
}

/* Upstream 3c8ea04 ends `return (uint32_t)(uintptr_t)vt;`: the fork's guest pointers go through H2G (the guest window
 * is not at host address 0), as the vtable always did here. */
uint32_t ff7_com_vtable(const ff7_com_method *methods, int count) {
    ff7_com_register(methods, count);
    uint32_t *vt = (uint32_t *)guest_calloc((size_t)count, 4);
    for (int i = 0; i < count; i++) vt[i] = method_va(&methods[i]);
    return H2G(vt);
}

uint32_t ff7_com_new(uint32_t vtable, uint32_t state_size) {
    uint32_t *obj = (uint32_t *)guest_calloc(1, 8u + state_size);
    obj[0] = vtable;
    obj[1] = 1;                                         /* reference count */
    return H2G(obj);
}

uint32_t ff7_guest_strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)guest_malloc(n);
    memcpy(p, s, n);
    return H2G(p);
}
