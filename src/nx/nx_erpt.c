#include "nx_erpt.h"
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include "nx_pure.h"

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

int nx_erpt_last_crash(char *out, size_t n, int64_t from, int64_t *when_out)
{
    Service r, mgr;
    int found = -1;
    if (n) out[0] = 0;
    if (when_out) *when_out = 0;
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
        uint32_t cand[12];
        const uint32_t nc = nx_erpt_candidates(list, from, 12, cand);   /* only reports from `from` on: not an old one */
        found = 0;
        for (uint32_t c = 0; c < nc && !out[0]; c++) {
            const uint32_t k = cand[c];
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
                    if (when_out) memcpy(when_out, list + 8 + k * NX_ERPT_ENTRY + NX_ERPT_WHEN, 8);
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
