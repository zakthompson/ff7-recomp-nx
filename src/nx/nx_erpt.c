#include "nx_erpt.h"
#include <stdio.h>
#include <string.h>

#include <switch.h>

static const char *meaning(const char *code)
{
    if (!strcmp(code, "2168-0000")) return "an instruction the processor doesn't know (undefined instruction)";
    if (!strcmp(code, "2168-0001")) return "a jump to a place with no code (instruction abort)";
    if (!strcmp(code, "2168-0002")) return "memory read or written where there is none (data abort)";
    if (!strcmp(code, "2168-0003")) return "a misaligned access";
    if (!strcmp(code, "2168-0006")) return "the program ended itself (a break)";
    if (!strcmp(code, "2168-0008")) return "a system call the kernel didn't allow (forbidden SVC)";
    return "a fault";
}

int nx_erpt_last_crash(char *out, size_t n)
{
    Service r, mgr;
    int found = -1;
    if (n) out[0] = 0;
    if (R_FAILED(smGetService(&r, "erpt:r"))) return -1;
    if (R_FAILED(serviceDispatch(&r, 1, .out_num_objects = 1, .out_objects = &mgr))) {
        serviceClose(&r);
        return -1;
    }
    static u8 list[0x15E8];
    static u8 head[0x400];
    const u32 type = 2;
    if (R_SUCCEEDED(serviceDispatchIn(&mgr, 0, type, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                      .buffers = {{list, sizeof list}}))) {
        u32 count = 0;
        memcpy(&count, list, 4);
        found = 0;
        for (u32 k = 0; k < count && k < 12 && !out[0]; k++) {
            Service rep;
            if (R_FAILED(serviceDispatch(&r, 0, .out_num_objects = 1, .out_objects = &rep))) break;
            struct { u8 id[20]; } in;
            memcpy(in.id, list + 8 + k * 0x70 + 4, 20);
            u32 got = 0;
            if (R_SUCCEEDED(serviceDispatchIn(&rep, 0, in)) &&
                R_SUCCEEDED(serviceDispatchOut(&rep, 1, got, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                               .buffers = {{head, sizeof head}}))) {
                for (u32 at = 0; at + 24 < got; at++) {
                    if (memcmp(head + at, "ErrorCode", 9) || (head[at + 9] & 0xE0) != 0xA0) continue;
                    const u32 len = head[at + 9] & 31;
                    char code[32] = {0};
                    memcpy(code, head + at + 10, len < 31 ? len : 31);
                    if (strncmp(code, "2168-", 5)) break;   /* the newest report is not a program fault; try the next */
                    snprintf(out, n, "error %s: %s", code, meaning(code));
                    found = 1;
                    break;
                }
            }
            serviceDispatch(&rep, 4);
            serviceClose(&rep);
        }
    }
    serviceClose(&mgr);
    serviceClose(&r);
    return found;
}
