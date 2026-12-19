/* nx_perf.c - see nx_perf.h. Pure: no platform headers. */
#include "nx_perf.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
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

void nx_perf_tag_apm(nx_perf_mode *m, uint32_t conf)
{
    if (!m->apm && !m->apm_mixed) { m->apm = conf; return; }
    if (m->apm != conf) m->apm_mixed = 1;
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
    outf(&o, " cmds ");
    avgmax(&o, &m->cmds);
    outf(&o, " waitSubmit ");
    avg(&o, &m->wait_submit);
    outf(&o, " | gpu ");
    avgmax(&o, &m->gpu);
    if (m->draws.n) outf(&o, " | draws %u", (unsigned)(m->draws.sum_us / m->draws.n));
    else outf(&o, " | draws -");
    if (m->apm_mixed) outf(&o, " | apm mixed");
    else if (m->apm) outf(&o, " | apm 0x%08" PRIX32, m->apm);
    /* resources and files */
    outf(&o, "\nnx: perf: mode %d res: tex+ %u %.1fMB %.0fms (rt %.0fms) upd %u %.1fMB %.0fms prog+ %u shader+ %u %.0fms",
         m->mode, (unsigned)m->tex.n, mb(m->tex.bytes), ms(m->tex.sum_us), ms(m->tex_rt.sum_us), (unsigned)m->upd_rt.n,
         mb(m->upd_rt.bytes), ms(m->upd_rt.sum_us), (unsigned)m->prog_rt.n, (unsigned)m->shader_rt.n,
         ms(m->prog_rt.sum_us + m->shader_rt.sum_us));
    outf(&o, " | io open %u %.1fms stat %u %.1fms extract %u %.1fMB %.0fms reads %u %.1fMB %.0fms max %.0fms decode %u %.0fms",
         (unsigned)m->open.n, ms(m->open.sum_us), (unsigned)m->stat.n, ms(m->stat.sum_us), (unsigned)m->extract.n,
         mb(m->extract.bytes), ms(m->extract.sum_us), (unsigned)m->read.n, mb(m->read.bytes), ms(m->read.sum_us),
         ms(m->read.max_us), (unsigned)m->decode.n, ms(m->decode.sum_us));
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
    for (int i = 0; i < 4; i++) pct_or_dash(&o, thr[i], s->cpu_pct[i]);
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
