#include "nx_erpt.h"
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include "nx_pure.h"

int nx_erpt_reports_since(int64_t from, nx_erpt_report *out, int max)
{
    Service r, mgr;
    int got_n = 0;
    if (max <= 0) return 0;
    if (R_FAILED(smGetService(&r, "erpt:r"))) return -1;
    if (R_FAILED(serviceDispatch(&r, 1, .out_num_objects = 1, .out_objects = &mgr))) {   /* OpenManager */
        serviceClose(&r);
        return -1;
    }
    static u8 list[0x15E8];
    static u8 body[0x2000];
    const u32 type = 2;
    if (R_FAILED(serviceDispatchIn(&mgr, 0, type, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                   .buffers = {{list, sizeof list}}))) {   /* GetReportList */
        serviceClose(&mgr);
        serviceClose(&r);
        return -1;
    }
    /* Task 10 E2 (R5 minor): every report in the window (the newest 12) is read, and the ones of this process's ProgramId
     * are kept first: the newest max of any program could leave ours out. A relaunch (and a start after a crash) runs
     * under the same host title, so a crash of ours carries this id; under another title nothing matches and the newest
     * max are kept, as before. */
    static nx_erpt_report all[12];
    uint64_t pid[12];
    uint32_t cand[12];
    const uint32_t nc = nx_erpt_candidates(list, from, 12, cand);
    for (uint32_t c = 0; c < nc; c++) {
        const uint32_t k = cand[c];
        const u8 *entry = list + 8 + k * NX_ERPT_ENTRY;
        nx_erpt_report *o = &all[got_n];
        memset(o, 0, sizeof *o);
        memcpy(&o->type, entry, 4);
        memcpy(&o->when, entry + NX_ERPT_WHEN, 8);
        Service rep;
        if (R_FAILED(serviceDispatch(&r, 0, .out_num_objects = 1, .out_objects = &rep))) break;   /* OpenReport */
        struct { u8 id[20]; } in;
        memcpy(in.id, entry + 4, 20);
        u32 size = 0;
        if (R_SUCCEEDED(serviceDispatchIn(&rep, 0, in)) &&
            R_SUCCEEDED(serviceDispatchOut(&rep, 1, size, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                           .buffers = {{body, sizeof body}}))) {   /* Open, Read */
            if (size > sizeof body) size = sizeof body;
            o->size = size;
            nx_erpt_error_code(body, size, o->code, sizeof o->code);
            nx_erpt_fields(body, size, o->fields, sizeof o->fields);
            nx_erpt_program_id(body, size, &pid[got_n]);
            got_n++;
        }
        serviceDispatch(&rep, 4);   /* Close */
        serviceClose(&rep);
    }
    serviceClose(&mgr);
    serviceClose(&r);
    u64 self = 0;   /* this process's ProgramId (as nx_heap_log_boot logs it); unknown: 0, the newest max */
    if (R_FAILED(svcGetInfo(&self, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0))) self = 0;
    uint32_t keep[12];
    const uint32_t kept = nx_erpt_prefer(pid, (uint32_t)got_n, self, (uint32_t)max, keep);
    for (uint32_t k = 0; k < kept; k++) out[k] = all[keep[k]];
    return (int)kept;
}
