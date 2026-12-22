/* nx_perf.c - see nx_perf.h. Pure: no platform headers. */
#include "nx_perf.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>

void nx_perf_reset(nx_perf *p) { memset(p, 0, sizeof *p); }

int nx_perf_slot(nx_perf *p, int mode)
{
    int i = 0;
    while (i < p->nmodes && p->m[i].mode != mode) i++;
    if (i < p->nmodes) return i;
    if (i == NX_PERF_MODES) { p->dropped++; return -1; }
    memset(&p->m[i], 0, sizeof p->m[i]);
    p->m[i].mode = mode;
    p->nmodes++;
    return i;
}

void nx_perf_stat_add(nx_perf_stat *s, uint64_t us)
{
    s->n++;
    s->sum_us += us;
    const uint32_t u = us > 0xffffffffu ? 0xffffffffu : (uint32_t)us;
    if (u > s->max_us) s->max_us = u;
}

void nx_perf_io_add(nx_perf_io *s, uint64_t us, uint64_t bytes)
{
    s->n++;
    s->sum_us += us;
    s->bytes += bytes;
    const uint32_t u = us > 0xffffffffu ? 0xffffffffu : (uint32_t)us;
    if (u > s->max_us) s->max_us = u;
}

void nx_perf_interval(nx_perf_mode *m, uint64_t interval_us, uint64_t limit_us, uint64_t frame_us, uint32_t undrawn)
{
    const uint64_t spent = limit_us + frame_us;
    m->frames++;
    m->undrawn += undrawn;
    nx_perf_stat_add(&m->work, interval_us > spent ? interval_us - spent : 0);
    nx_perf_stat_add(&m->limit, limit_us);
}

void nx_perf_interp(nx_perf_mode *m, uint32_t va, uint64_t us, uint64_t steps)
{
    nx_perf_stat_add(&m->interp, us);
    m->interp_steps += steps;
    int i = 0;
    while (i < m->nfns && m->fn[i].va != va) i++;
    if (i == m->nfns) {
        if (i == NX_PERF_FNS) { m->fn_lost++; return; }
        m->fn[i].va = va;
        m->fn[i].calls = 0;
        m->fn[i].us = 0;
        m->nfns++;
    }
    m->fn[i].calls++;
    m->fn[i].us += us;
}

void nx_perf_wmesh(nx_perf_mode *m, uint32_t kept, uint32_t shadow, uint32_t of)
{
    m->wmesh_n++;
    m->wmesh_kept += kept;
    m->wmesh_shadow += shadow;
    m->wmesh_of = of;
}

void nx_perf_terrain(nx_perf_mode *m, uint64_t us, uint32_t blocks)
{
    nx_perf_stat_add(&m->terrain, us);
    m->terrain_blocks += blocks;
}

void nx_perf_lit(nx_perf_mode *m, int lean_set, uint32_t lean, uint32_t full, uint32_t box)
{
    m->lit_n[lean_set != 0]++;
    m->lit_lean += lean;
    m->lit_full += full;
    m->lit_box = box;
}

void nx_perf_tag_apm(nx_perf_mode *m, uint32_t conf)
{
    if (!m->apm && !m->apm_mixed) { m->apm = conf; return; }
    if (m->apm != conf) m->apm_mixed = 1;
}

void nx_perf_tag_finish(nx_perf_mode *m, int finish)
{
    if (!finish) return;
    if (!m->finish_tag && !m->finish_mixed) { m->finish_tag = finish; return; }
    if (m->finish_tag != finish) m->finish_mixed = 1;
}

int nx_perf_present_bucket(uint64_t us)
{
    static const uint64_t edge[NX_PERF_PRESENT - 1] = { 17500, 25000, 34000, 50000 };
    int b = 0;
    while (b < NX_PERF_PRESENT - 1 && us > edge[b]) b++;
    return b;
}

/* ---- formatting ---- */

typedef struct { char *buf; size_t n, len; int bad; } out_t;

static void outf(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void outf(out_t *o, const char *fmt, ...)
{
    if (o->bad) return;
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(o->buf + o->len, o->n - o->len, fmt, ap);
    va_end(ap);
    if (r < 0 || (size_t)r >= o->n - o->len) { o->bad = 1; return; }
    o->len += (size_t)r;
}

static double ms(uint64_t us) { return us / 1000.0; }

/* "avg/max" in ms, or "-/-" with no samples */
static void avgmax(out_t *o, const nx_perf_stat *s)
{
    if (!s->n) { outf(o, "-/-"); return; }
    outf(o, "%.1f/%.1f", ms(s->sum_us / s->n), ms(s->max_us));
}

static void avg(out_t *o, const nx_perf_stat *s)
{
    if (!s->n) { outf(o, "-"); return; }
    outf(o, "%.1f", ms(s->sum_us / s->n));
}

static double mb(uint64_t bytes) { return bytes / (1024.0 * 1024.0); }

void nx_perf_count_text(uint64_t v, char *buf, size_t n)
{
    if (v >= 1000000) snprintf(buf, n, "%.1fM", v / 1000000.0);
    else if (v >= 10000) snprintf(buf, n, "%.1fK", v / 1000.0);
    else snprintf(buf, n, "%" PRIu64, v);
}

int nx_perf_mode_lines(const nx_perf *p, int i, char *buf, size_t n)
{
    if (i < 0 || i >= p->nmodes || !n) return 0;
    const nx_perf_mode *m = &p->m[i];
    out_t o = { buf, n, 0, 0 };
    buf[0] = 0;
    /* where the frame's time goes */
    outf(&o, "nx: perf: mode %d n %u undrawn %u | work ", m->mode, (unsigned)m->frames, (unsigned)m->undrawn);
    avgmax(&o, &m->work);
    outf(&o, " limit ");
    avg(&o, &m->limit);
    outf(&o, " bgfx.frame ");
    avgmax(&o, &m->frame);
    outf(&o, " | rt submit ");
    avgmax(&o, &m->submit);
    outf(&o, " flip ");
    avgmax(&o, &m->flip);
    outf(&o, " swap ");
    avgmax(&o, &m->swap);
    outf(&o, " finish ");
    avgmax(&o, &m->finish);
    outf(&o, " cmds ");
    avgmax(&o, &m->cmds);
    outf(&o, " waitSubmit ");
    avg(&o, &m->wait_submit);
    outf(&o, " | gpu ");
    avgmax(&o, &m->gpu);
    if (m->draws.n) outf(&o, " | draws %u", (unsigned)(m->draws.sum_us / m->draws.n));
    else outf(&o, " | draws -");
    uint64_t presents = 0;
    for (int b = 0; b < NX_PERF_PRESENT; b++) presents += m->present[b];
    if (presents) {
        outf(&o, " | present ");
        for (int b = 0; b < NX_PERF_PRESENT; b++) outf(&o, "%s%u", b ? "/" : "", (unsigned)m->present[b]);
    } else {
        outf(&o, " | present -");
    }
    if (m->wmesh_n)
        outf(&o, " | wmesh kept %u shadow %u of %u", (unsigned)(m->wmesh_kept / m->wmesh_n),
             (unsigned)(m->wmesh_shadow / m->wmesh_n), (unsigned)m->wmesh_of);
    if (m->terrain.n) {
        outf(&o, " | terrain ");
        avgmax(&o, &m->terrain);
        outf(&o, " blocks %.1f", (double)m->terrain_blocks / m->terrain.n);
    }
    const uint32_t lit = m->lit_n[0] + m->lit_n[1];
    if (lit)
        outf(&o, " | lit %s: lean %.1f full %.1f box %u", !m->lit_n[0] ? "lean" : !m->lit_n[1] ? "ffnx" : "both",
             (double)m->lit_lean / lit, (double)m->lit_full / lit, (unsigned)m->lit_box);
    if (m->apm_mixed) outf(&o, " | apm mixed");
    else if (m->apm) outf(&o, " | apm 0x%08" PRIX32, m->apm);
    if (m->finish_mixed) outf(&o, " | finish mixed");
    else if (m->finish_tag) outf(&o, " | finish %s", m->finish_tag == NX_PERF_FINISH_SKIP ? "skip" : "keep");
    /* resources and files */
    outf(&o, "\nnx: perf: mode %d res: tex+ %u %.1fMB %.0fms (rt %.0fms) upd %u %.1fMB %.0fms prog+ %u shader+ %u %.0fms",
         m->mode, (unsigned)m->tex.n, mb(m->tex.bytes), ms(m->tex.sum_us), ms(m->tex_rt.sum_us), (unsigned)m->upd_rt.n,
         mb(m->upd_rt.bytes), ms(m->upd_rt.sum_us), (unsigned)m->prog_rt.n, (unsigned)m->shader_rt.n,
         ms(m->prog_rt.sum_us + m->shader_rt.sum_us));
    outf(&o, " | io open %u %.1fms (failed %u) stat %u %.1fms extract %u %.1fMB %.0fms reads %u %.1fMB %.0fms max %.0fms "
         "decode %u %.0fms", (unsigned)m->open.n, ms(m->open.sum_us), (unsigned)m->open_failed, (unsigned)m->stat.n, ms(m->stat.sum_us), (unsigned)m->extract.n,
         mb(m->extract.bytes), ms(m->extract.sum_us), (unsigned)m->read.n, mb(m->read.bytes), ms(m->read.sum_us),
         ms(m->read.max_us), (unsigned)m->decode.n, ms(m->decode.sum_us));
    if (m->tex_kept.n || m->tex_aside)
        outf(&o, " | kept %u %.1fMB, aside %.1fMB", (unsigned)m->tex_kept.n, mb(m->tex_kept.bytes), mb(m->tex_aside));
    /* the interpreter: the most expensive functions first */
    char calls[16], steps[16];
    nx_perf_count_text(m->interp.n, calls, sizeof calls);
    nx_perf_count_text(m->interp_steps, steps, sizeof steps);
    outf(&o, "\nnx: perf: mode %d interp: %d fn %s calls %s steps %.1fms max %.1fms", m->mode, m->nfns, calls, steps,
         ms(m->interp.sum_us), ms(m->interp.max_us));
    if (m->fn_lost) outf(&o, " (%u calls of further functions not named)", (unsigned)m->fn_lost);
    if (m->nfns) {
        int used[NX_PERF_FNS] = { 0 };
        outf(&o, ";");
        outf(&o, " top");
        for (int t = 0; t < NX_PERF_TOP && t < m->nfns; t++) {
            int best = -1;
            for (int k = 0; k < m->nfns; k++)
                if (!used[k] && (best < 0 || m->fn[k].us > m->fn[best].us)) best = k;
            used[best] = 1;
            outf(&o, " 0x%08" PRIX32 " %.1fms", m->fn[best].va, ms(m->fn[best].us));
        }
    }
    return o.bad ? 0 : (int)o.len;
}

int nx_perf_window_text(const nx_perf *p, char *buf, size_t n)
{
    if (!n) return 0;
    out_t o = { buf, n, 0, 0 };
    buf[0] = 0;
    if (p->dropped) outf(&o, "nx: perf: %u sample(s) in more than %d modes not counted", (unsigned)p->dropped, NX_PERF_MODES);
    if (o.bad) { buf[0] = 0; return 0; }
    /* Whole modes only. Every mode but the last keeps NX_PERF_NOROOM bytes free for the line that says how many modes
     * did not fit: a mode that does not fit is left out with the ones after it, and counted on that line. */
    int i = 0;
    for (; i < p->nmodes; i++) {
        const size_t at = o.len, sep = at ? 1 : 0, keep = i + 1 < p->nmodes ? NX_PERF_NOROOM : 0;
        if (at + sep + keep + 1 >= n) break;
        const int r = nx_perf_mode_lines(p, i, buf + at + sep, n - at - sep - keep);
        if (!r) { buf[at] = 0; break; }
        if (sep) buf[at] = '\n';
        o.len = at + sep + (size_t)r;
    }
    if (i < p->nmodes) {
        const size_t at = o.len;
        outf(&o, "%snx: perf: %d mode(s) not logged (no room)", at ? "\n" : "", p->nmodes - i);
        if (o.bad) { buf[at] = 0; o.len = at; }
    }
    return (int)o.len;
}

int nx_perf_pct(uint64_t v0, uint64_t v1, uint64_t t0, uint64_t t1)
{
    if (!t0 || t1 <= t0) return -1;
    const uint64_t dv = v1 > v0 ? v1 - v0 : 0, dt = t1 - t0;
    const uint64_t pct = (dv * 100 + dt / 2) / dt;
    return pct > 100 ? 100 : (int)pct;
}

static void pct_or_dash(out_t *o, const char *name, int v)
{
    if (v < 0) outf(o, " %s -", name);
    else outf(o, " %s %d", name, v);
}

int nx_perf_sys_line(const nx_perf_sys *s, char *buf, size_t n)
{
    if (!n) return 0;
    out_t o = { buf, n, 0, 0 };
    buf[0] = 0;
    outf(&o, "nx: perf: sys");
    for (int i = 0; i < 3; i++) {
        if (s->clk_mhz[i] < 0) outf(&o, "%s-", i ? "/" : " ");
        else outf(&o, "%s%d", i ? "/" : " ", s->clk_mhz[i]);
    }
    outf(&o, " MHz apm conf ");
    if (s->apm_conf) outf(&o, "0x%08" PRIX32, s->apm_conf);
    else outf(&o, "-");
    outf(&o, " %s |", s->docked < 0 ? "-" : s->docked ? "docked" : "handheld");
    outf(&o, " cpu%%");
    static const char *const thr[4] = { "game", "render", "main", "feeder" };
    for (int i = 0; i < 4; i++) {
        pct_or_dash(&o, thr[i], s->cpu_pct[i]);
        if (i != 1) continue;
        /* the render thread's core and its time per core */
        if (s->render_core < 0) outf(&o, " (core -, by core");
        else outf(&o, " (core %d, by core", s->render_core);
        for (int c = 0; c < 3; c++) {
            if (s->render_core_pct[c] < 0) outf(&o, "%s-", c ? "/" : " ");
            else outf(&o, "%s%d", c ? "/" : " ", s->render_core_pct[c]);
        }
        outf(&o, ")");
    }
    outf(&o, " | idle%%");
    static const char *const core[3] = { "c0", "c1", "c2" };
    for (int i = 0; i < 3; i++) pct_or_dash(&o, core[i], s->idle_pct[i]);
    outf(&o, " | audio mix ");
    avgmax(&o, &s->audio);
    outf(&o, " ms per 10 ms block, underruns %u", (unsigned)s->underruns);
    return o.bad ? 0 : (int)o.len;
}

/* ---- the battle GPU clock experiment ---- */

/* switchbrew, "PTM services", apm's PerformanceConfiguration table (read 2026-12-19): the configuration id and its
 * CPU/GPU/EMC clocks in MHz. alt_ok: a handheld (ApmPerformanceMode_Normal) configuration of the retail table. Not
 * allowed: the 0x0001xxxx ids (0x00010001 and 0x00020000 are docked-only, 0x00010002 and 0x00020002 SDEV-only, and
 * 0x00010000 is the docked default), and the 7.0.0+ CPU-boost ids 0x92220009-0x9222000C (GPU 76.8 MHz, the system's
 * loading boost). */
static const nx_perf_apm_conf k_apm[] = {
    { 0x00010000u, "1020/384/1600", 0 },
    { 0x00010001u, "1020/768/1600", 0 },
    { 0x00010002u, "1224/691.2/1600", 0 },
    { 0x00020000u, "1020/230.4/1600", 0 },
    { 0x00020001u, "1020/307.2/1600", 1 },
    { 0x00020002u, "1224/230.4/1600", 0 },
    { 0x00020003u, "1020/307.2/1331.2", 1 },   /* the handheld default */
    { 0x00020004u, "1020/384/1331.2", 1 },
    { 0x00020005u, "1020/307.2/1065.6", 1 },
    { 0x00020006u, "1020/384/1065.6", 1 },
    { 0x92220007u, "1020/460.8/1600", 1 },
    { 0x92220008u, "1020/460.8/1331.2", 1 },
    { 0x92220009u, "1785/76.8/1600", 0 },
    { 0x9222000Au, "1785/76.8/1331.2", 0 },
    { 0x9222000Bu, "1020/76.8/1600", 0 },
    { 0x9222000Cu, "1020/76.8/1331.2", 0 },
};

const nx_perf_apm_conf *nx_perf_apm_find(uint32_t id)
{
    for (size_t i = 0; i < sizeof k_apm / sizeof k_apm[0]; i++)
        if (k_apm[i].id == id) return &k_apm[i];
    return NULL;
}

int nx_perf_apm_allow_text(char *buf, size_t n)
{
    if (!n) return 0;
    out_t o = { buf, n, 0, 0 };
    buf[0] = 0;
    for (size_t i = 0; i < sizeof k_apm / sizeof k_apm[0]; i++)
        if (k_apm[i].alt_ok) outf(&o, "%s0x%08" PRIX32, o.len ? " " : "", k_apm[i].id);
    if (o.bad) { buf[0] = 0; return 0; }
    return (int)o.len;
}

int nx_perf_apm_parse(const char *text, uint32_t *out)
{
    if (!text) return 0;
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    uint32_t v = 0;
    int digits = 0;
    for (;; p++) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
        else break;
        if (++digits > 8) return 0;
        v = v << 4 | (uint32_t)d;
    }
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!digits || *p || !v) return 0;
    *out = v;
    return 1;
}

uint32_t nx_perf_apm_battle_config(unsigned k, int handheld, uint32_t alt, uint32_t stock)
{
    if (!handheld) return 0;
    return k && k % 2 == 0 ? alt : stock;
}

/* ---- hitches ---- */

const char *const nx_perf_file_kind[NX_PERF_F_N] = { "fopen", "stat", "access", "find", "scan", "map", "modstat",
                                                    "extract", "absent", "list", "write", "close", "seek" };
const char *const nx_perf_cmd_name[NX_PERF_CMD_N] = { "tex+", "upd", "prog", "buf", "tex-", "fb", "read", "other" };

int nx_perf_cmd_group(unsigned c)
{
    /* bgfx_p.h CommandBuffer::Enum, in its order */
    static const unsigned char g[35] = {
        NX_PERF_CMD_OTHER, NX_PERF_CMD_OTHER,                                       /* RendererInit, ShutdownBegin */
        NX_PERF_CMD_BUF, NX_PERF_CMD_BUF, NX_PERF_CMD_BUF, NX_PERF_CMD_BUF,         /* VertexLayout, IB, VB, DynIB */
        NX_PERF_CMD_BUF, NX_PERF_CMD_BUF, NX_PERF_CMD_BUF,                          /* UpdateDynIB, DynVB, UpdateDynVB */
        NX_PERF_CMD_PROG, NX_PERF_CMD_PROG,                                         /* CreateShader, CreateProgram */
        NX_PERF_CMD_TEX, NX_PERF_CMD_UPD, NX_PERF_CMD_OTHER, NX_PERF_CMD_OTHER,     /* Create/Update/Clear/ResizeTexture */
        NX_PERF_CMD_FB, NX_PERF_CMD_FB,                                             /* Create/ResizeFrameBuffer */
        NX_PERF_CMD_BUF,                                                            /* CreateUniform */
        NX_PERF_CMD_OTHER, NX_PERF_CMD_OTHER, NX_PERF_CMD_OTHER,                    /* UpdateViewName, InvalidateOcclusion, SetName */
        NX_PERF_CMD_OTHER, NX_PERF_CMD_OTHER,                                       /* End, RendererShutdownEnd */
        NX_PERF_CMD_BUF, NX_PERF_CMD_BUF, NX_PERF_CMD_BUF, NX_PERF_CMD_BUF,         /* Destroy VertexLayout, IB, VB, DynIB */
        NX_PERF_CMD_BUF,                                                            /* DestroyDynamicVertexBuffer */
        NX_PERF_CMD_PROG, NX_PERF_CMD_PROG,                                         /* DestroyShader, DestroyProgram */
        NX_PERF_CMD_TEXDEL, NX_PERF_CMD_FB, NX_PERF_CMD_BUF,                        /* DestroyTexture, FrameBuffer, Uniform */
        NX_PERF_CMD_READ, NX_PERF_CMD_READ,                                         /* ReadTexture, ReadBuffer */
    };
    return c < sizeof g ? g[c] : NX_PERF_CMD_OTHER;
}

void nx_perf_hitch_reset(nx_perf_hitch *h)
{
    /* everything but the kept paths' texts (nops says which are in use): about 1 KB less to clear per frame */
    memset(h, 0, offsetof(nx_perf_hitch, op));
    h->mode = h->field = h->battle = -1;
    h->nops = 0;
    memset(&h->rt_n, 0, sizeof *h - offsetof(nx_perf_hitch, rt_n));
}

const char *nx_perf_hitch_path(const char *path)
{
    if (!path) return "";
    const char *g = strstr(path, "/game/");
    if (g) return g + 6;
    static const char *const keep[] = { "modcache/", "mods/" };   /* beside the game folder (ff7_boot.c) */
    for (size_t i = 0; i < sizeof keep / sizeof keep[0]; i++) {
        const char *k = strstr(path, keep[i]);
        if (k && (k == path || k[-1] == '/')) return k;
    }
    return path;
}

void nx_perf_hitch_file(nx_perf_hitch *h, int kind, uint64_t us, int fail, const char *path)
{
    if (kind < 0 || kind >= NX_PERF_F_N) return;
    nx_perf_fop *f = &h->f[kind];
    f->n++;
    f->fail += fail ? 1u : 0u;
    f->us += us;
    if (kind == NX_PERF_F_MAP) return;   /* inside the call that mapped it (its fopen, stat...), which is named */
    if (kind == NX_PERF_F_ABSENT || kind == NX_PERF_F_LIST || kind == NX_PERF_F_SEEK)
        return;   /* from memory, inside a call, or a seek: counted only */
    const uint32_t u = us > 0xffffffffu ? 0xffffffffu : (uint32_t)us;
    int at = h->nops;
    if (at == NX_PERF_HITCH_OPS) {   /* full: replace the fastest, if this one is slower */
        at = 0;
        for (int i = 1; i < NX_PERF_HITCH_OPS; i++) if (h->op[i].us < h->op[at].us) at = i;
        if (h->op[at].us >= u) return;
    } else {
        h->nops++;
    }
    nx_perf_hitch_op *o = &h->op[at];
    o->us = u;
    o->kind = (uint8_t)kind;
    o->fail = fail ? 1 : 0;
    snprintf(o->path, sizeof o->path, "%s", nx_perf_hitch_path(path));
}

/* the render frame with the most command time, of all seen (the first seen, then a strictly longer one) */
static void hitch_most(nx_perf_hitch *h, const nx_perf_rtf *r, int at)
{
    if ((h->rt_n == 0 && h->prev_n == 0) || r->cmds_us > h->most.cmds_us) {
        h->most_at = at;
        h->most = *r;
    }
}

void nx_perf_hitch_after(nx_perf_hitch *h, uint64_t interval_us)
{
    if (h->after_n >= NX_PERF_HITCH_AFTER) return;
    h->after_n++;
    const uint32_t us = interval_us > 0xffffffffu ? 0xffffffffu : (uint32_t)interval_us;
    if (us > h->after_us) h->after_us = us;
}

void nx_perf_hitch_rt_prev(nx_perf_hitch *h, const nx_perf_rtf *r, int at)
{
    hitch_most(h, r, at);
    if (r->submit_us > h->prev_submit_us) h->prev_submit_us = r->submit_us;
    if (r->cmds_us > h->prev_cmds_us) h->prev_cmds_us = r->cmds_us;
    if (r->flip_us > h->prev_flip_us) h->prev_flip_us = r->flip_us;
    h->prev_n++;
}

void nx_perf_hitch_rt(nx_perf_hitch *h, const nx_perf_rtf *r)
{
    hitch_most(h, r, h->rt_n);
    if (h->rt_n == 0) h->own = *r;
    if (r->submit_us > h->max_submit_us) h->max_submit_us = r->submit_us;
    if (r->cmds_us > h->max_cmds_us) h->max_cmds_us = r->cmds_us;
    if (r->flip_us > h->max_flip_us) h->max_flip_us = r->flip_us;
    h->rt_n++;
}

int nx_perf_hitch_is(const nx_perf_hitch *h)
{
    if (h->interval_us > NX_PERF_HITCH_US) return 1;
    return h->rt_n > 0 && (uint64_t)h->own.submit_us + h->own.cmds_us + h->own.flip_us > NX_PERF_HITCH_US;
}

static void fop_out(out_t *o, const nx_perf_hitch *h, int k, int fail)
{
    const nx_perf_fop *f = &h->f[k];
    outf(o, " %s %u/%.1f", nx_perf_file_kind[k], (unsigned)f->n, ms(f->us));
    if (fail) outf(o, " (fail %u)", (unsigned)f->fail);
}

int nx_perf_hitch_text(const nx_perf_hitch *h, char *buf, size_t n)
{
    if (!n) return 0;
    out_t o = { buf, n, 0, 0 };
    buf[0] = 0;
    const uint64_t unattr = h->work_us > h->timed_us ? h->work_us - h->timed_us : 0;
    outf(&o, "nx: perf: hitch mode %d field ", h->mode);
    if (h->field >= 0) outf(&o, "%d", h->field); else outf(&o, "-");
    outf(&o, " battle ");
    if (h->battle >= 0) outf(&o, "%d", h->battle); else outf(&o, "-");
    outf(&o, " frame %.1f ms | work %.1f limit %.1f bgfx.frame %.1f | timed %.1f unattributed %.1f", ms(h->interval_us),
         ms(h->work_us), ms(h->limit_us), ms(h->frame_us), ms(h->timed_us), ms(unattr));
    outf(&o, " | boost %s %.1f | after %d max %.1f", h->boost_us ? "on" : "off", ms(h->boost_us), h->after_n,
         ms(h->after_us));
    outf(&o, "\nnx: perf: hitch files:");
    for (int k = NX_PERF_F_FOPEN; k <= NX_PERF_F_SCAN; k++) fop_out(&o, h, k, 1);
    fop_out(&o, h, NX_PERF_F_WRITE, 0);
    fop_out(&o, h, NX_PERF_F_CLOSE, 0);
    outf(&o, " seek %u", (unsigned)h->f[NX_PERF_F_SEEK].n);
    outf(&o, " absent %u list %u/%.1f (untyped %u)", (unsigned)h->f[NX_PERF_F_ABSENT].n, (unsigned)h->f[NX_PERF_F_LIST].n,
         ms(h->f[NX_PERF_F_LIST].us), (unsigned)h->list_untyped);
    const nx_perf_fop *map = &h->f[NX_PERF_F_MAP];
    outf(&o, " | map %u/%.1f (rel %u/%.1f, missing %u) | mod stat %u/%.1f extract %u/%.1f/%.1f", (unsigned)map->n,
         ms(map->us), (unsigned)h->map_rel_n, ms(h->map_rel_us), (unsigned)map->fail,
         (unsigned)h->f[NX_PERF_F_MODSTAT].n, ms(h->f[NX_PERF_F_MODSTAT].us), (unsigned)h->f[NX_PERF_F_EXTRACT].n,
         mb(h->extract_bytes), ms(h->f[NX_PERF_F_EXTRACT].us));
    outf(&o, " | pgen %u/%.1f pmem %u/%u", (unsigned)h->pgen.n, ms(h->pgen.sum_us), (unsigned)h->pmem_create,
         (unsigned)h->pmem_read);
    outf(&o, " | reads %u/%.1f/%.1f | lzss %u/%.1f | tex game %u/%.1f mod %u/%.1f/%.1f (png %u/%.1f)",
         (unsigned)h->read.n, mb(h->read.bytes), ms(h->read.sum_us), (unsigned)h->lzss.n, ms(h->lzss.sum_us),
         (unsigned)h->tex_game.n, ms(h->tex_game.sum_us), (unsigned)h->tex_mod.n, mb(h->tex_mod.bytes),
         ms(h->tex_mod.sum_us), (unsigned)h->decode.n, ms(h->decode.sum_us));
    if (h->tex_kept.n) outf(&o, " kept %u/%.1f", (unsigned)h->tex_kept.n, mb(h->tex_kept.bytes));
    outf(&o, " | interp %.1f", ms(h->interp_us));
    if (!h->rt_n) {
        outf(&o, "\nnx: perf: hitch rt: - (its render frame was not found)");
    } else {
        outf(&o, "\nnx: perf: hitch rt: submit %.1f cmds %.1f flip %.1f | prev %d max submit %.1f cmds %.1f flip %.1f | "
                 "next %d max submit %.1f cmds %.1f flip %.1f | cmds by type (%+d):", ms(h->own.submit_us),
             ms(h->own.cmds_us), ms(h->own.flip_us), h->prev_n, ms(h->prev_submit_us), ms(h->prev_cmds_us),
             ms(h->prev_flip_us), h->rt_n - 1, ms(h->max_submit_us), ms(h->max_cmds_us), ms(h->max_flip_us), h->most_at);
        for (int c = 0; c < NX_PERF_CMD_N; c++)
            outf(&o, " %s %u/%.1f", nx_perf_cmd_name[c], (unsigned)h->most.cmd_n[c], ms(h->most.cmd_us[c]));
    }
    /* the calls, slowest first */
    int used[NX_PERF_HITCH_OPS] = { 0 };
    for (int t = 0; t < h->nops; t++) {
        int best = -1;
        for (int k = 0; k < h->nops; k++)
            if (!used[k] && (best < 0 || h->op[k].us > h->op[best].us)) best = k;
        used[best] = 1;
        const nx_perf_hitch_op *p = &h->op[best];
        outf(&o, "\nnx: perf: hitch file %.1f %s %s %s", ms(p->us), nx_perf_file_kind[p->kind], p->fail ? "fail" : "ok",
             p->path[0] ? p->path : "-");
    }
    return o.bad ? 0 : (int)o.len;
}

/* "0", "1" or "alt" (surrounding blanks ignored, any case): 0, 1, 2, or -1 */
static int parse_01alt(const char *text)
{
    if (!text) return -1;
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    const size_t n = (size_t)(e - p);
    if (n == 1 && p[0] == '0') return 0;
    if (n == 1 && p[0] == '1') return 1;
    if (n == 3 && (p[0] | 0x20) == 'a' && (p[1] | 0x20) == 'l' && (p[2] | 0x20) == 't') return 2;
    return -1;
}

_Static_assert(NX_PERF_NOFINISH_OFF == 0 && NX_PERF_NOFINISH_ALL == 1 && NX_PERF_NOFINISH_ALT == 2 && NX_BOOST_OFF == 0 &&
               NX_BOOST_ALL == 1 && NX_BOOST_ALT == 2, "parse_01alt's values are both settings'");
int nx_perf_nofinish_parse(const char *text) { return parse_01alt(text); }

int nx_perf_bufring_parse(const char *text)
{
    if (!text) return -1;
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    if (e - p == 1 && (p[0] == '0' || p[0] == '1')) return p[0] - '0';
    return -1;
}

int nx_perf_nofinish_skip(int setting, int in_battle, unsigned k)
{
    if (setting == NX_PERF_NOFINISH_ALL) return 1;
    if (setting == NX_PERF_NOFINISH_ALT) return in_battle && k && k % 2 == 0;
    return 0;
}

int nx_perf_battle_step(nx_perf_battle *b, int mode, unsigned *k)
{
    const int battle = mode == 1;
    int r = 0;
    if (battle) {
        b->out = 0;
        if (!b->in) { b->in = 1; b->count++; r = 1; }
    } else if (b->in && ++b->out >= NX_PERF_BATTLE_OUT) {
        b->in = 0;
        b->out = 0;
        r = -1;
    }
    *k = b->count;
    return r;
}

void nx_perf_apm_init(nx_perf_apm *s, uint32_t alt, uint32_t stock)
{
    memset(s, 0, sizeof *s);
    s->alt = alt;
    s->stock = s->set = stock;
}

static nx_perf_apm_action apm_act(int act, uint32_t conf, unsigned k, const char *why)
{
    nx_perf_apm_action a = { act, conf, k, why };
    return a;
}

nx_perf_apm_action nx_perf_apm_step(nx_perf_apm *s, int in_battle, unsigned k, int handheld, int exiting)
{
    if (!s->alt) return apm_act(NX_PERF_APM_NONE, 0, k, "");
    if (s->set != s->stock) {
        /* stock back: at the teardown (twice at most; the exit paths try again), or when the battle is over (once;
         * a failed restore waits for the exit) */
        if (exiting) return s->restore_tries < 2 ? apm_act(NX_PERF_APM_SET, s->stock, k, "the game's teardown")
                                                 : apm_act(NX_PERF_APM_NONE, 0, k, "");
        if (!in_battle) return s->restore_tries == 0 ? apm_act(NX_PERF_APM_SET, s->stock, k, "left")
                                                     : apm_act(NX_PERF_APM_NONE, 0, k, "");
    }
    if (exiting || s->off || !in_battle || k == s->acted) return apm_act(NX_PERF_APM_NONE, 0, k, "");
    /* a battle's entry (a missed leave included: the next battle's own configuration replaces the last one's) */
    s->acted = k;
    const uint32_t conf = nx_perf_apm_battle_config(k, handheld, s->alt, s->stock);
    if (!conf) {
        if (s->set != s->stock) return apm_act(NX_PERF_APM_SET, s->stock, k, "docked");
        if (s->said_docked) return apm_act(NX_PERF_APM_NONE, 0, k, "");
        s->said_docked = 1;
        return apm_act(NX_PERF_APM_SAY_DOCKED, 0, k, "");
    }
    return apm_act(NX_PERF_APM_SET, conf, k, "");
}

nx_perf_apm_action nx_perf_apm_exit(nx_perf_apm *s, unsigned k, const char *why)
{
    if (s->set == s->stock) return apm_act(NX_PERF_APM_NONE, 0, k, "");
    return apm_act(NX_PERF_APM_SET, s->stock, k, why);
}

void nx_perf_apm_done(nx_perf_apm *s, const nx_perf_apm_action *a, int ok)
{
    if (a->act != NX_PERF_APM_SET) return;
    const int restore = a->conf == s->stock && s->set != s->stock;
    if (ok) {
        s->set = a->conf;
        if (restore) s->restore_tries = 0;
        return;
    }
    s->off = 1;
    if (restore) s->restore_tries++;
}

uint32_t nx_perf_apm_effect(const nx_perf_apm *s, int handheld)
{
    return s->alt && handheld ? s->set : 0;
}

/* ---- Switch 1's battle clock policy ---- */

int nx_bclk_parse(const char *text)
{
    if (!text) return -1;
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    if (e - p == 1 && p[0] >= '0' && p[0] <= '2') return p[0] - '0';
    return -1;
}

int nx_bclk_choose(const char *knob, const char *experiment, int *from)
{
    if (experiment && *experiment) { *from = NX_BCLK_FROM_EXPERIMENT; return NX_BCLK_OFF; }
    if (!knob || !*knob) { *from = NX_BCLK_FROM_UNSET; return NX_BCLK_DEFAULT; }
    const int v = nx_bclk_parse(knob);
    if (v < 0) { *from = NX_BCLK_FROM_INVALID; return NX_BCLK_DEFAULT; }
    *from = NX_BCLK_FROM_KNOB;
    return v;
}

uint32_t nx_bclk_conf(int want, uint32_t stock)
{
    return want == NX_BCLK_W_BOOST ? NX_BCLK_BOOST_CONF : want == NX_BCLK_W_BATTLE ? NX_BCLK_BATTLE_CONF : stock;
}

int nx_bclk_late(int measured, uint64_t interval_us, uint64_t wait_us, uint64_t frame_us)
{
    if (!measured) return -1;
    const uint64_t spent = wait_us + frame_us;
    const uint64_t work_us = interval_us > spent ? interval_us - spent : 0;   /* nx_perf_interval's work */
    return interval_us > NX_BCLK_LATE_PRESENT_US && work_us < NX_BCLK_LATE_WORK_US && wait_us < NX_BCLK_LATE_WAIT_US;
}

void nx_bclk_init(nx_bclk *s, int setting)
{
    memset(s, 0, sizeof *s);
    s->setting = setting;
    s->want = NX_BCLK_W_STOCK;
}

int nx_bclk_frame(nx_bclk *s, int step, unsigned k, int handheld, uint64_t now_us, int late)
{
    s->k = k;
    if (s->setting == NX_BCLK_OFF || s->off) {
        s->in = s->docked = 0;
        return s->want = NX_BCLK_W_STOCK;
    }
    if (step > 0) {   /* a battle's entry (a missed leave included: the new battle starts over) */
        s->in = handheld;
        s->docked = !handheld;
        s->want = handheld ? NX_BCLK_W_BATTLE : NX_BCLK_W_STOCK;
        s->changed_us = s->late_us = now_us;
        memset(s->ring, 0, sizeof s->ring);
        s->pos = s->nlate = 0;
        s->frames = s->judged = 0;
        return s->want;
    }
    if (step < 0) {   /* left: stock at once, whatever the gap */
        s->in = s->docked = 0;
        return s->want = NX_BCLK_W_STOCK;
    }
    if (!s->in || !handheld) return s->want;
    if (s->frames < 0xFFFFFu) s->frames++;
    if (late >= 0 && s->judged < 0xFFFFFu) s->judged++;
    if (s->setting != NX_BCLK_BOOST) return s->want;
    const unsigned l = late > 0 && s->judged > NX_BCLK_ENTRY_GRACE;   /* the entry's grace: not late */
    s->nlate = s->nlate - s->ring[s->pos] + l;
    s->ring[s->pos] = (unsigned char)l;
    s->pos = (s->pos + 1) % NX_BCLK_WINDOW;
    if (l) s->late_us = now_us;
    if (now_us - s->changed_us < NX_BCLK_GAP_US) return s->want;
    if (s->want == NX_BCLK_W_BATTLE && s->nlate >= NX_BCLK_BOOST_LATE) {
        s->want = NX_BCLK_W_BOOST;
        s->changed_us = now_us;
    } else if (s->want == NX_BCLK_W_BOOST && now_us - s->late_us >= NX_BCLK_QUIET_US) {
        s->want = NX_BCLK_W_BATTLE;
        s->changed_us = now_us;
    }
    return s->want;
}

void nx_bclk_stop(nx_bclk *s)
{
    s->off = 1;
    s->in = s->docked = 0;
    s->want = NX_BCLK_W_STOCK;
}

uint64_t nx_bclk_pack(const nx_bclk *s)
{
    const uint64_t nlate = s->nlate > 31 ? 31 : s->nlate;
    const uint64_t frames = s->frames > 0xFFFFFu ? 0xFFFFFu : s->frames;
    const uint64_t judged = s->judged > 0xFFFFFu ? 0xFFFFFu : s->judged;
    return (uint64_t)(s->want & 3) | (uint64_t)(s->docked ? 1 : 0) << 2 | nlate << 3 | frames << 8 | judged << 28 |
           (uint64_t)(s->k & 0xFFFFu) << 48;
}

nx_bclk_pub nx_bclk_unpack(uint64_t w)
{
    nx_bclk_pub p;
    p.want = (int)(w & 3);
    p.docked = (int)(w >> 2 & 1);
    p.nlate = (unsigned)(w >> 3 & 31);
    p.frames = (unsigned)(w >> 8 & 0xFFFFFu);
    p.judged = (unsigned)(w >> 28 & 0xFFFFFu);
    p.k = (unsigned)(w >> 48 & 0xFFFFu);
    return p;
}

void nx_bclk_apm_init(nx_bclk_apm *s, uint32_t stock)
{
    memset(s, 0, sizeof *s);
    s->stock = s->set = stock;
}

static nx_bclk_action bclk_act(int act, uint32_t conf, unsigned k, const char *why)
{
    nx_bclk_action a = { act, conf, k, why };
    return a;
}

/* battle cur's numbers to its line (the boost in place counted up to now) */
static void bclk_close(nx_bclk_apm *s, uint64_t now_us)
{
    if (!s->cur.k) return;
    if (s->set == NX_BCLK_BOOST_CONF && s->set != s->stock) s->cur.boost_us += now_us - s->boost_t0;
    s->done = s->cur;
    memset(&s->cur, 0, sizeof s->cur);
}

nx_bclk_action nx_bclk_apm_step(nx_bclk_apm *s, int want, unsigned k, int docked, int exiting, uint64_t now_us)
{
    if (exiting || s->off) want = NX_BCLK_W_STOCK;
    if (docked && !exiting && !s->off && !s->said_docked && want == NX_BCLK_W_STOCK) {
        s->said_docked = 1;
        return bclk_act(NX_BCLK_ACT_SAY_DOCKED, 0, k, "");
    }
    const uint32_t conf = nx_bclk_conf(want, s->stock);
    if (want != NX_BCLK_W_STOCK && s->cur.k && k != s->cur.k) {
        /* a missed leave (the pump was behind): the last battle's line, and this one's numbers start here */
        const uint32_t was = s->set;
        bclk_close(s, now_us);
        s->cur.k = k;
        if (was == NX_BCLK_BOOST_CONF) s->boost_t0 = now_us;
    }
    if (conf == s->set) {
        if (!s->again || exiting || s->off) return bclk_act(NX_BCLK_ACT_NONE, 0, k, "");
        return bclk_act(NX_BCLK_ACT_SET, conf, s->cur.k ? s->cur.k : k, NX_BCLK_WHY_AGAIN);
    }
    if (conf == s->stock) {
        /* a restore: once while the game runs after a failure (then the teardown's and the exit paths'), twice at the
         * teardown */
        if (exiting ? s->restore_tries >= 2 : s->restore_tries >= 1) return bclk_act(NX_BCLK_ACT_NONE, 0, k, "");
        return bclk_act(NX_BCLK_ACT_SET, conf, s->cur.k ? s->cur.k : k,
                        exiting ? "the game's teardown" : s->off ? "off" : "left");
    }
    return bclk_act(NX_BCLK_ACT_SET, conf, k, "");
}

void nx_bclk_apm_counts(nx_bclk_apm *s, unsigned k, unsigned frames, unsigned judged)
{
    if (!s->cur.k || k != s->cur.k) return;
    s->cur.frames = frames;
    s->cur.judged = judged;
}

void nx_bclk_apm_again(nx_bclk_apm *s) { s->again = 1; }

nx_bclk_action nx_bclk_apm_exit(nx_bclk_apm *s, const char *why)
{
    if (s->set == s->stock) return bclk_act(NX_BCLK_ACT_NONE, 0, s->cur.k, "");
    return bclk_act(NX_BCLK_ACT_SET, s->stock, s->cur.k, why);
}

void nx_bclk_apm_done(nx_bclk_apm *s, const nx_bclk_action *a, int ok, uint64_t now_us)
{
    if (a->act != NX_BCLK_ACT_SET) return;
    s->again = 0;
    if (ok && a->conf == s->set) return;   /* set again after the CPU boost: no change */
    const int restore = a->conf == s->stock && s->set != s->stock;
    if (!ok) {
        s->off = 1;
        if (restore) s->restore_tries++;
        return;
    }
    if (restore) {
        s->restore_tries = 0;
        bclk_close(s, now_us);
        s->set = a->conf;
        return;
    }
    if (s->set == NX_BCLK_BOOST_CONF && s->set != s->stock) s->cur.boost_us += now_us - s->boost_t0;
    if (!s->cur.k) {   /* from stock: a battle's clocks begin */
        memset(&s->cur, 0, sizeof s->cur);
        s->cur.k = a->k;
    }
    if (a->conf == NX_BCLK_BOOST_CONF && s->set != NX_BCLK_BOOST_CONF) {
        s->cur.boosts++;
        s->boost_t0 = now_us;
    }
    s->set = a->conf;
}

int nx_bclk_apm_take_line(nx_bclk_apm *s, char *buf, size_t n, char *warn, size_t wn)
{
    if (wn) warn[0] = 0;
    if (!n) return 0;
    buf[0] = 0;
    if (!s->done.k) return 0;
    const nx_bclk_line l = s->done;
    memset(&s->done, 0, sizeof s->done);
    const int r = snprintf(buf, n, "nx: battle clock: battle %u: 384 MHz, boosted %u time(s), %.1f s at 460.8 MHz, "
                           "%u frame(s) judged", l.k, l.boosts, (double)l.boost_us / 1e6, l.judged);
    if (r < 0 || (size_t)r >= n) { buf[0] = 0; return 0; }
    if (wn && l.frames >= NX_BCLK_BLIND_FRAMES && !l.judged) {
        const int w = snprintf(warn, wn, "nx: battle clock: battle %u: no frame judged in %u frames: the battle clock saw "
                               "no frame ends or no frame-limiter wait (is ff7_platform_window still called after "
                               "bgfx::frame?); late frames cannot boost", l.k, l.frames);
        if (w < 0 || (size_t)w >= wn) warn[0] = 0;
    }
    return r;
}

/* ---- Switch 1's CPU boost while a frame is stalled ---- */

int nx_boost_parse(const char *text) { return parse_01alt(text); }

/* The game thread's word: held (bit 0), working (bit 1), good frames in a row (6 bits, held at 63: a second of a pump
 * stuck on the card), blind (bit 8), the drawn frame's number (7 bits, never 0), and above them the game frame's own work
 * in us: while working as the time it is counted from (own work = now - it), else as it stands. */
#define BOOST_GOOD_MAX 63u
static unsigned word_good(uint64_t word) { return (unsigned)(word >> 2 & BOOST_GOOD_MAX); }
static unsigned word_frame(uint64_t word) { return (unsigned)(word >> 9 & (NX_BOOST_TICKS - 1)); }

/* the frame n (0 to 126) after frame, and how many frames b is after a: the numbers run from 1 to 127 and round */
static unsigned frame_after(unsigned frame, unsigned n) { return (frame - 1 + n) % (NX_BOOST_TICKS - 1) + 1; }
static unsigned frames_from(unsigned a, unsigned b) { return (b + NX_BOOST_TICKS - 1 - a) % (NX_BOOST_TICKS - 1); }

static uint64_t boost_pack(const nx_boost_frames *f)
{
    if (!f->seq) return 0;
    const uint64_t v = f->working ? f->since_us - f->own_us : f->own_us;
    return v << 16 | (uint64_t)f->seq << 9 | (uint64_t)(f->blind >= NX_BOOST_BLIND_FRAMES) << 8 | (uint64_t)f->good << 2 |
           (uint64_t)(f->working ? 1 : 0) << 1 | (uint64_t)(f->held ? 1 : 0);
}

/* the own work up to now into own_us */
static void boost_stop(nx_boost_frames *f, uint64_t now_us)
{
    if (f->working) f->own_us += now_us - f->since_us;
    f->working = 0;
}

/* mode (16 bits) and battle (24), both plus 1 so that 0 is "not known", and k (24) */
uint64_t nx_boost_scene(int mode, int battle, unsigned k)
{
    return (uint64_t)((unsigned)(mode + 1) & 0xFFFFu) << 48 | (uint64_t)((unsigned)(battle + 1) & 0xFFFFFFu) << 24 |
           (uint64_t)(k & 0xFFFFFFu);
}

uint64_t nx_boost_tick(nx_boost_frames *f, uint64_t now_us, int held, uint64_t scene)
{
    boost_stop(f, now_us);
    const int good = f->seq && f->own_us < NX_BOOST_GOOD_MS * 1000u;
    f->good = !good ? 0 : f->good < BOOST_GOOD_MAX ? f->good + 1 : BOOST_GOOD_MAX;
    f->blind = !f->waiting || f->held ? 0 : f->blind < NX_BOOST_BLIND_FRAMES ? f->blind + 1 : f->blind;
    f->seq = f->seq ? frame_after(f->seq, 1) : 1;
    __atomic_store_n(&f->tick_us[f->seq], now_us, __ATOMIC_RELAXED);
    __atomic_store_n(&f->scene[f->seq], scene, __ATOMIC_RELAXED);
    f->own_us = 0;
    f->waiting = 0;
    f->held = held;
    return boost_pack(f);
}

uint64_t nx_boost_work(nx_boost_frames *f, uint64_t now_us, int on)
{
    boost_stop(f, now_us);
    f->working = on;
    f->since_us = now_us;
    f->waiting = !on;
    return boost_pack(f);
}

uint64_t nx_boost_undrawn(nx_boost_frames *f, uint64_t now_us)
{
    f->own_us = 0;
    f->since_us = now_us;
    return boost_pack(f);
}

int nx_boost_blind(uint64_t word) { return (int)(word >> 8 & 1); }

void nx_boost_init(nx_boost *s, int setting)
{
    memset(s, 0, sizeof *s);
    s->setting = setting;
}

int nx_boost_step(nx_boost *s, uint64_t word, int held, int exiting, uint64_t now_us)
{
    const uint64_t v = word >> 16;
    const unsigned frame = word_frame(word), good = word_good(word);
    const int working = (int)(word >> 1 & 1);
    if (s->setting == NX_BOOST_OFF) return NX_BOOST_ACT_NONE;
    if (exiting) s->ended = 1;
    if (s->off || s->ended) {   /* Normal back when it is not: a failed off is tried once more here, then at the exit */
        s->stall = 0;
        return s->on && s->off_tries < 2 ? NX_BOOST_ACT_OFF : NX_BOOST_ACT_NONE;
    }
    if (word & 1) held = 1;
    if (s->stall) {
        /* the stalled frame is not a good one itself, so good counts frames drawn since */
        int over = held || (frame != s->frame && good >= NX_BOOST_OFF_FRAMES);
        if (!over && now_us - s->stall_t0 >= NX_BOOST_MAX_MS * 1000u) {
            over = s->capped = 1;
            s->frame = frame;
            if (s->on) s->caps++;
        }
        if (!over) return NX_BOOST_ACT_NONE;
        s->stall = 0;
        return s->on ? NX_BOOST_ACT_OFF : NX_BOOST_ACT_NONE;
    }
    if (held) return NX_BOOST_ACT_NONE;
    if (s->capped) {
        if (frame == s->frame || !good) return NX_BOOST_ACT_NONE;
        s->capped = 0;
    }
    if (!working || now_us < v || now_us - v < NX_BOOST_ON_MS * 1000u) return NX_BOOST_ACT_NONE;
    s->stall = 1;
    s->stall_t0 = now_us;
    s->frame = frame;
    s->own_us = now_us - v;
    s->boosted_this = 0;
    s->stalls++;
    return s->setting == NX_BOOST_ALT && (s->stalls & 1) ? NX_BOOST_ACT_NONE : NX_BOOST_ACT_ON;
}

int nx_boost_exit(nx_boost *s)
{
    s->ended = 1;
    s->stall = 0;
    return s->on ? NX_BOOST_ACT_OFF : NX_BOOST_ACT_NONE;
}

int nx_boost_done(nx_boost *s, int act, int ok, uint64_t now_us)
{
    if (act == NX_BOOST_ACT_ON) {
        if (!ok) { s->off = 1; return 0; }
        s->on = s->boosted_this = 1;
        s->on_t0 = now_us;
        s->boosted++;
    } else if (act == NX_BOOST_ACT_OFF) {
        if (nx_boost_holds(s)) s->boosted_us += now_us - s->on_t0;   /* a retry: counted at the first try */
        if (ok) { s->on = 0; return 1; }
        s->off = 1;
        s->off_tries++;
    }
    return 0;
}

int nx_boost_holds(const nx_boost *s) { return s->on && !s->off; }

/* Bit 0: boosted now. Then the time the total is counted from (boosted: total = now - it), else the total itself. */
uint64_t nx_boost_word(const nx_boost *s)
{
    return nx_boost_holds(s) ? (s->on_t0 - s->boosted_us) << 1 | 1 : s->boosted_us << 1;
}

uint64_t nx_boost_total(uint64_t word, uint64_t now_us)
{
    const uint64_t v = word >> 1;
    if (!(word & 1)) return v;
    return now_us > v ? now_us - v : 0;
}

static uint64_t frame_tick(const nx_boost_frames *f, unsigned frame)
{
    return __atomic_load_n(&f->tick_us[frame], __ATOMIC_RELAXED);
}

/* the stall that waited for the frames after it, with those drawn by now */
static nx_boost_stall meter_close(nx_boost_meter *m, const nx_boost_frames *f, unsigned frame)
{
    m->pending = 0;
    if (m->done.cut) return m->done;
    const unsigned drawn = frames_from(m->end, frame);
    m->done.after_n = drawn < NX_BOOST_AFTER ? (int)drawn : NX_BOOST_AFTER;
    for (unsigned i = 0; i < (unsigned)m->done.after_n; i++) {
        const uint64_t us = frame_tick(f, frame_after(m->end, i + 1)) - frame_tick(f, frame_after(m->end, i));
        if (us > m->done.after_us) m->done.after_us = us;
    }
    return m->done;
}

int nx_boost_meter_step(nx_boost_meter *m, const nx_boost *s, const nx_boost_frames *f, uint64_t word, int held,
                        nx_boost_stall out[2])
{
    const unsigned frame = word_frame(word), good = word_good(word);
    const int stop = s->off || s->ended;
    int n = 0;
    if (m->open) {
        if (s->stalls == m->cur.n) {
            m->cur.boosted |= s->boosted_this;
            m->cur.capped |= s->capped;
        }
        const int over = frame != m->frame && good;   /* as nx_boost_step: good counts frames drawn since */
        if (over || held || (word & 1) || stop) {
            if (m->pending) out[n++] = meter_close(m, f, frame);
            m->end = over ? frame_after(frame, NX_BOOST_TICKS - 1 - (good - 1)) : frame;
            m->end_us = over ? frame_tick(f, m->end) : 0;
            m->cur.cut = !over;
            if (over) m->cur.len_us = m->end_us - m->start_us;
            const uint64_t scene = __atomic_load_n(&f->scene[m->end], __ATOMIC_RELAXED);
            m->cur.mode = (int)(scene >> 48) - 1;
            m->cur.battle = (int)(scene >> 24 & 0xFFFFFFu) - 1;
            m->cur.k = (unsigned)(scene & 0xFFFFFFu);
            m->done = m->cur;
            m->pending = 1;
            m->open = 0;
        }
    }
    if (s->stalls != m->cur.n) {
        memset(&m->cur, 0, sizeof m->cur);
        m->open = 1;
        m->cur.n = s->stalls;
        m->frame = s->frame;
        m->start_us = frame_tick(f, s->frame);
        m->cur.gap_us = m->end_us ? (int64_t)(m->start_us - m->end_us) : -1;
    }
    if (m->pending && (m->done.cut || stop || frames_from(m->end, frame) >= NX_BOOST_AFTER))
        out[n++] = meter_close(m, f, frame);
    return n;
}

int nx_boost_stall_line(const nx_boost_stall *s, char *buf, size_t n)
{
    out_t o = { buf, n, 0, 0 };
    if (!n) return 0;
    outf(&o, "nx: load boost: stall %u: ", s->n);
    if (s->cut) outf(&o, "cut short"); else outf(&o, "length %.1f ms", ms(s->len_us));
    outf(&o, ", %s%s, mode %d battle %d #%u, gap ", s->boosted ? "boosted" : "not boosted", s->capped ? ", at the cap" : "",
         s->mode, s->battle, s->k);
    if (s->gap_us < 0) outf(&o, "-"); else outf(&o, "%.1f ms", ms((uint64_t)s->gap_us));
    outf(&o, ", after %d max %.1f ms", s->after_n, ms(s->after_us));
    return o.bad ? 0 : (int)o.len;
}
