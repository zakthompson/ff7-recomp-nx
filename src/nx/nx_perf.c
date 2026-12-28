/* nx_perf.c - see nx_perf.h. Pure: no platform headers. */
#include "nx_perf.h"
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>

#define TURN 6.283185307179586   /* a circle */

void nx_perf_reset(nx_perf *p) { memset(p, 0, sizeof *p); }

int nx_perf_slot(nx_perf *p, int mode) { return nx_perf_slot_in(p, mode, 0); }

int nx_perf_slot_in(nx_perf *p, int mode, int scene)
{
    int i = 0;
    while (i < p->nmodes && (p->m[i].mode != mode || p->m[i].scene != scene)) i++;
    if (i < p->nmodes) return i;
    if (i == NX_PERF_MODES) { p->dropped++; return -1; }
    memset(&p->m[i], 0, sizeof p->m[i]);
    p->m[i].mode = mode;
    p->m[i].scene = scene;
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

void nx_perf_wmesh(nx_perf_mode *m, uint32_t kept, uint32_t shadow, uint32_t of, uint32_t draws, uint32_t sdraws)
{
    m->wmesh_n++;
    m->wmesh_kept += kept;
    m->wmesh_shadow += shadow;
    m->wmesh_of = of;
    m->wmesh_draws += draws;
    m->wmesh_sdraws += sdraws;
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

void nx_perf_field_tiles(nx_perf_mode *m, uint64_t us, uint32_t tiles)
{
    m->tiles += tiles;
    m->tiles_us += us;
}

void nx_perf_field_model(nx_perf_mode *m, uint64_t us, uint32_t parts, uint64_t draw_us)
{
    m->models++;
    m->parts += parts;
    m->models_us += us > draw_us ? us - draw_us : 0;
    m->draw_us += draw_us;
}

void nx_perf_shown_add(nx_perf_mode *m, const nx_perf_picture *p)
{
    nx_perf_shown *t = &m->shown;
    const int first = !(t->ok + t->repeat + t->lost);
    if (first || p->room < t->room_min) t->room_min = p->room;
    if (first || p->early < t->early_min) t->early_min = p->early;
    *(p->what == NX_PERF_SHOWN_OK ? &t->ok : p->what == NX_PERF_SHOWN_REPEAT ? &t->repeat : &t->lost) += 1;
    t->two += p->two != 0;
    t->gpu_late += p->gpu_late != 0;
    t->room += p->room;
    t->early += p->early;
    t->start += p->start;
    t->queue_x += cos(p->queue / p->refresh * TURN);
    t->queue_y += sin(p->queue / p->refresh * TURN);
    t->refresh = p->refresh;
}

void nx_perf_undrawn_work(nx_perf_mode *m, uint64_t us)
{
    nx_perf_stat_add(&m->undrawn_work, us);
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

void nx_perf_tag_native(nx_perf_mode *m, int turn)
{
    if (!turn) return;
    if (!m->native_tag) m->native_tag = turn;
    if (m->native_tag != turn) m->native_mixed = 1;
}

void nx_perf_tag_pace(nx_perf_mode *m, int turn)
{
    if (!turn) return;
    if (!m->pace_tag) m->pace_tag = turn;
    if (m->pace_tag != turn) m->pace_mixed = 1;
}

/* ---- the GPU's passes ---- */

void nx_perf_pass_view(nx_perf_passes *s, uint32_t view, int role)
{
    if (view < NX_PERF_PASS_VIEWS && role >= 0 && role < NX_PERF_PASS_N) s->next[view] = (unsigned char)role;
}

void nx_perf_pass_sent(nx_perf_passes *s, uint32_t frame, int mode, int scene)
{
    nx_perf_pass_frame *f = &s->ring[s->sent++ % NX_PERF_PASS_FRAMES];
    f->frame = frame;
    f->kept = 1;
    f->mode = mode;
    f->scene = scene;
    memcpy(f->role, s->next, sizeof f->role);
    memset(s->next, NX_PERF_PASS_OTHER, sizeof s->next);
}

int nx_perf_pass_result(nx_perf_passes *s, uint32_t frame, uint32_t view, uint64_t begin, uint64_t end, int lost, nx_perf_pass_sum *done)
{
    int whole = 0;
    if (s->open && (int32_t)(frame - s->of.frame) < 0) return 0;
    if (s->open && lost) s->bad = 1;
    if (s->open && frame != s->of.frame) {
        s->open = 0;
        if (!s->bad && s->last - s->first <= NX_PERF_PASS_LONG) {
            done->mode = s->of.mode;
            done->scene = s->of.scene;
            done->seen = s->seen;
            memcpy(done->ns, s->ns, sizeof done->ns);
            whole = 1;
        }
    }
    if (!s->open) {
        s->open = 1;
        s->bad = 1;   /* until its roles are found */
        s->of.frame = frame;
        for (int i = 0; i < NX_PERF_PASS_FRAMES; i++) {
            if (!s->ring[i].kept || s->ring[i].frame != frame) continue;
            s->of = s->ring[i];
            s->bad = lost;
        }
        s->first = s->last = begin;
        s->seen = 0;
        memset(s->ns, 0, sizeof s->ns);
    }
    if (end < begin || end < s->last) { s->bad = 1; return whole; }
    const int role = s->bad || view >= NX_PERF_PASS_VIEWS ? NX_PERF_PASS_OTHER : s->of.role[view];
    s->ns[role] += end - s->last;
    s->seen |= 1u << role;
    s->last = end;
    return whole;
}

void nx_perf_pass_add(nx_perf_mode *m, const nx_perf_pass_sum *f)
{
    m->pass_n++;
    m->pass_seen |= f->seen;
    for (int i = 0; i < NX_PERF_PASS_N; i++) {
        m->pass_ns[i] += f->ns[i];
        if (f->ns[i] > m->pass_max[i]) m->pass_max[i] = f->ns[i];
    }
}

void nx_perf_prims(nx_perf_mode *m, uint64_t prims)
{
    m->prims_n++;
    m->prims += prims;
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

/* FF7_GPU_PASSES' part of a frame line */
static void passes(out_t *o, const nx_perf_mode *m)
{
    static const struct { const char *name; int role; } col[] = {
        { "shadow", NX_PERF_PASS_SHADOW }, { "scene", NX_PERF_PASS_SCENE }, { "menu", NX_PERF_PASS_MENU },
        { "post", NX_PERF_PASS_POST }, { "over", NX_PERF_PASS_OVERLAY }, { "other", NX_PERF_PASS_OTHER } };
    uint64_t sum = 0;
    outf(o, " | pass n %" PRIu32, m->pass_n);
    for (size_t i = 0; i < sizeof col / sizeof col[0]; i++) {
        const int r = col[i].role;
        sum += m->pass_ns[r];
        if (m->pass_seen & 1u << r) outf(o, " %s %.2f/%.2f", col[i].name, m->pass_ns[r] / 1e6 / m->pass_n, m->pass_max[r] / 1e6);
        else outf(o, " %s -/-", col[i].name);
    }
    if (m->pass_n) outf(o, " sum %.2f", sum / 1e6 / m->pass_n);
    else outf(o, " sum -");
    if (m->prims_n) outf(o, " prims %" PRIu64, m->prims / m->prims_n);
    else outf(o, " prims -");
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
    const nx_perf_shown *sh = &m->shown;
    const uint32_t shown = sh->ok + sh->repeat + sh->lost;
    if (shown) {
        const double at = atan2(sh->queue_y, sh->queue_x) / TURN * sh->refresh;
        outf(&o, " | shown ok %u repeat %u lost %u room %.1f/%.1f early %.1f/%.1f queue %.1f start %.1f two %u gpu late %u", (unsigned)sh->ok,
             (unsigned)sh->repeat, (unsigned)sh->lost, sh->room / shown, sh->room_min, sh->early / shown, sh->early_min,
             at < 0 ? at + sh->refresh : at, sh->start / shown, (unsigned)sh->two, (unsigned)sh->gpu_late);
    }
    if (m->wmesh_n)
        outf(&o, " | wmesh kept %u shadow %u of %u draws %u+%u", (unsigned)(m->wmesh_kept / m->wmesh_n),
             (unsigned)(m->wmesh_shadow / m->wmesh_n), (unsigned)m->wmesh_of, (unsigned)(m->wmesh_draws / m->wmesh_n),
             (unsigned)(m->wmesh_sdraws / m->wmesh_n));
    if (m->terrain.n) {
        outf(&o, " | terrain ");
        avgmax(&o, &m->terrain);
        outf(&o, " blocks %.1f", (double)m->terrain_blocks / m->terrain.n);
    }
    const uint32_t lit = m->lit_n[0] + m->lit_n[1];
    if (lit)
        outf(&o, " | lit %s: lean %.1f full %.1f box %u", !m->lit_n[0] ? "lean" : !m->lit_n[1] ? "ffnx" : "both",
             (double)m->lit_lean / lit, (double)m->lit_full / lit, (unsigned)m->lit_box);
    const double game_frames = (double)m->frames + m->undrawn;
    if (m->mode == 0 && game_frames > 0 && (m->tiles || m->models)) {
        outf(&o, " | field tiles %.0f %.1f models %.0f/%.0f %.1f draw %.1f undrawn ", m->tiles / game_frames,
             ms(m->tiles_us) / game_frames, m->models / game_frames, m->parts / game_frames, ms(m->models_us) / game_frames,
             ms(m->draw_us) / game_frames);
        avg(&o, &m->undrawn_work);
    }
    if (m->apm_mixed) outf(&o, " | apm mixed");
    else if (m->apm) outf(&o, " | apm 0x%08" PRIX32, m->apm);
    if (m->finish_mixed) outf(&o, " | finish mixed");
    else if (m->finish_tag) outf(&o, " | finish %s", m->finish_tag == NX_PERF_FINISH_SKIP ? "skip" : "keep");
    static const char *const native[] = { "", "on", "off", "part", "none" };
    if (m->native_tag) outf(&o, " | native %s", m->native_mixed ? "mixed" : native[m->native_tag]);
    static const char *const pace[] = { "", "lock", "edge", "none" };
    if (m->pace_tag) outf(&o, " | pace %s", m->pace_mixed ? "mixed" : pace[m->pace_tag]);
    static const char *const scenes[NX_PERF_SCENE_N] = { "", "rgba16", "rgb10a2", "full", "screen" };
    if (m->scene > 0 && m->scene < NX_PERF_SCENE_N) outf(&o, " | scene %s", scenes[m->scene]);
    if (m->pass_n || m->prims_n) passes(&o, m);
    /* resources and files */
    outf(&o, "\nnx: perf: mode %d res: tex+ %u %.1fMB %.0fms (rt %.0fms) upd %u %.1fMB %.0fms prog+ %u shader+ %u %.0fms",
         m->mode, (unsigned)m->tex.n, mb(m->tex.bytes), ms(m->tex.sum_us), ms(m->tex_rt.sum_us), (unsigned)m->upd_rt.n,
         mb(m->upd_rt.bytes), ms(m->upd_rt.sum_us), (unsigned)m->prog_rt.n, (unsigned)m->shader_rt.n,
         ms(m->prog_rt.sum_us + m->shader_rt.sum_us));
    outf(&o, " | io open %u %.1fms (failed %u) stat %u %.1fms extract %u %.1fMB %.0fms reads %u %.1fMB %.0fms max %.0fms "
         "decode %u %.0fms", (unsigned)m->open.n, ms(m->open.sum_us), (unsigned)m->open_failed, (unsigned)m->stat.n, ms(m->stat.sum_us), (unsigned)m->extract.n,
         mb(m->extract.bytes), ms(m->extract.sum_us), (unsigned)m->read.n, mb(m->read.bytes), ms(m->read.sum_us),
         ms(m->read.max_us), (unsigned)m->decode.n, ms(m->decode.sum_us));
    if (m->tbuf_rt.n || m->tbuf_rt.sum_us)
        outf(&o, " | tbuf+ %u %.1fMB %.1fms", (unsigned)m->tbuf_rt.n, mb(m->tbuf_rt.bytes), ms(m->tbuf_rt.sum_us));
    if (m->tex_kept.n || m->tex_aside)
        outf(&o, " | kept %u %.1fMB, aside %.1fMB", (unsigned)m->tex_kept.n, mb(m->tex_kept.bytes), mb(m->tex_aside));
    if (m->bo_hit.n || m->bo_made.n || m->bo_del.n)
        outf(&o, " | bo hit %u %.1fMB %.1fms made %u %.1fMB %.1fms del %u %.1fms", (unsigned)m->bo_hit.n, mb(m->bo_hit.bytes),
             ms(m->bo_hit.sum_us), (unsigned)m->bo_made.n, mb(m->bo_made.bytes), ms(m->bo_made.sum_us), (unsigned)m->bo_del.n,
             ms(m->bo_del.sum_us));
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
    if (!strncmp(path, "iro:/", 5)) return path;   /* a mod's file read in place: <mod>/<file>, as in modcache/ */
    static const char *const keep[] = { "modcache/", "mods/" };   /* beside the game folder (ff7_boot.c) */
    for (size_t i = 0; i < sizeof keep / sizeof keep[0]; i++) {
        const char *k = strstr(path, keep[i]);
        if (k && (k == path || k[-1] == '/')) return k;
    }
    const char *g = strstr(path, "/game/");        /* last: a mod may have a folder of that name */
    return g ? g + 6 : path;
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
    if (h->interval_us > NX_PERF_HITCH_US || h->drain.n) return 1;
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
    if (h->drain.n) outf(&o, " | drain %u/%.1f/%.1f finish %.1f", (unsigned)h->drain.n, mb(h->drain.bytes),
                         ms(h->drain.sum_us), ms(h->own.drain_us));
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

int nx_perf_nofinish_parse(const char *text)
{
    if (!text) return -1;
    const char *p = text;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    const size_t n = (size_t)(e - p);
    if (n == 1 && p[0] == '0') return NX_PERF_NOFINISH_OFF;
    if (n == 1 && p[0] == '1') return NX_PERF_NOFINISH_ALL;
    if (n == 3 && (p[0] | 0x20) == 'a' && (p[1] | 0x20) == 'l' && (p[2] | 0x20) == 't') return NX_PERF_NOFINISH_ALT;
    return -1;
}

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
    if (interval_us >= NX_BCLK_LATE_STOP_US) return 0;
    const uint64_t spent = wait_us + frame_us;
    const uint64_t work_us = interval_us > spent ? interval_us - spent : 0;   /* nx_perf_interval's work */
    return interval_us > NX_BCLK_LATE_PRESENT_US && work_us < NX_BCLK_LATE_WORK_US && wait_us < NX_BCLK_LATE_WAIT_US;
}

const char *nx_bclk_name(unsigned id, char *buf, size_t n)
{
    snprintf(buf, n, "%s %u", id & NX_BCLK_MAP_BIT ? "map visit" : "battle", id & ~NX_BCLK_MAP_BIT);
    return buf;
}

unsigned nx_bclk_window(unsigned id)
{
    return id & NX_BCLK_MAP_BIT ? NX_BCLK_MAP_WINDOW : NX_BCLK_WINDOW;
}

void nx_bclk_init(nx_bclk *s, int battle, int map)
{
    memset(s, 0, sizeof *s);
    s->battle = battle;
    s->map = map;
    s->want = NX_BCLK_W_STOCK;
}

/* a battle or a visit to the map begins: everything counted for the one before starts over */
static int bclk_enter(nx_bclk *s, int scene, unsigned id, int setting, int handheld, uint64_t now_us)
{
    s->scene = scene;
    s->k = id;
    s->in = handheld && setting != NX_BCLK_OFF;
    s->docked = !handheld && setting != NX_BCLK_OFF;
    s->want = s->in ? NX_BCLK_W_BATTLE : NX_BCLK_W_STOCK;
    s->changed_us = s->late_us = now_us;
    memset(s->ring, 0, sizeof s->ring);
    s->pos = s->nlate = 0;
    s->frames = s->judged = 0;
    return s->want;
}

static int bclk_leave(nx_bclk *s)
{
    s->scene = NX_BCLK_NO_SCENE;
    s->in = s->docked = 0;
    return s->want = NX_BCLK_W_STOCK;
}

int nx_bclk_frame(nx_bclk *s, int step, unsigned k, int mode, int lit, int handheld, uint64_t now_us, int late)
{
    if (s->off) return bclk_leave(s);
    const int map = mode == NX_BCLK_MODE_MAP && lit && s->map != NX_BCLK_OFF;
    if (step > 0) {   /* a battle's entry (a missed leave included: the new battle starts over) */
        s->from_map = s->scene == NX_BCLK_MAP_SCENE;
        return bclk_enter(s, NX_BCLK_BATTLE_SCENE, k & ~NX_BCLK_MAP_BIT, s->battle, handheld, now_us);
    }
    if (s->scene == NX_BCLK_BATTLE_SCENE && step == 0) {
        if (mode != NX_BCLK_MODE_BATTLE) return s->want;   /* over, or a mode that flickers: nx_perf_battle_step says */
    } else if (map) {
        if (s->scene != NX_BCLK_MAP_SCENE) {
            s->visits++;
            const unsigned id = NX_BCLK_MAP_BIT | (s->visits & ~NX_BCLK_MAP_BIT);
            return bclk_enter(s, NX_BCLK_MAP_SCENE, id, s->map, handheld, now_us);
        }
        if (s->docked && handheld) return bclk_enter(s, NX_BCLK_MAP_SCENE, s->k, s->map, handheld, now_us);   /* undocked */
    } else if (s->scene == NX_BCLK_MAP_SCENE && mode == NX_BCLK_MODE_SWIRL) {
        return s->want;
    } else if (s->scene == NX_BCLK_BATTLE_SCENE && s->from_map && s->in && mode == NX_BCLK_MODE_MENU) {
        s->scene = NX_BCLK_RESULTS_SCENE;
        s->changed_us = now_us;
        return s->want = NX_BCLK_W_BATTLE;
    } else if (s->scene == NX_BCLK_RESULTS_SCENE && mode == NX_BCLK_MODE_MENU &&
               now_us - s->changed_us <= NX_BCLK_RESULTS_US) {
        return s->want;
    } else {
        return bclk_leave(s);   /* stock at once, whatever the gap */
    }
    if (!s->in || !handheld) return s->want;
    if (s->frames < 0xFFFFFu) s->frames++;
    if (late >= 0 && s->judged < 0xFFFFFu) s->judged++;
    if ((s->scene == NX_BCLK_MAP_SCENE ? s->map : s->battle) != NX_BCLK_BOOST) return s->want;
    const unsigned l = late > 0 && s->judged > NX_BCLK_ENTRY_GRACE;   /* the entry's grace: not late */
    s->nlate = s->nlate - s->ring[s->pos] + l;
    s->ring[s->pos] = (unsigned char)l;
    s->pos = (s->pos + 1) % nx_bclk_window(s->k);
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
    bclk_leave(s);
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

uint32_t nx_bclk_stock_of(uint32_t read)
{
    return read == NX_BCLK_BATTLE_CONF || read == NX_BCLK_BOOST_CONF ? NX_BCLK_STOCK_CONF : read;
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
    if (conf == s->set) return bclk_act(NX_BCLK_ACT_NONE, 0, k, "");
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

nx_bclk_action nx_bclk_apm_exit(nx_bclk_apm *s, const char *why)
{
    if (s->set == s->stock) return bclk_act(NX_BCLK_ACT_NONE, 0, s->cur.k, "");
    return bclk_act(NX_BCLK_ACT_SET, s->stock, s->cur.k, why);
}

void nx_bclk_apm_done(nx_bclk_apm *s, const nx_bclk_action *a, int ok, uint64_t now_us)
{
    if (a->act != NX_BCLK_ACT_SET) return;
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
    char name[24];
    nx_bclk_name(l.k, name, sizeof name);
    memset(&s->done, 0, sizeof s->done);
    const int r = snprintf(buf, n, "nx: battle clock: %s: 384 MHz, boosted %u time(s), %.1f s at 460.8 MHz, "
                           "%u frame(s) judged", name, l.boosts, (double)l.boost_us / 1e6, l.judged);
    if (r < 0 || (size_t)r >= n) { buf[0] = 0; return 0; }
    if (wn && l.frames >= NX_BCLK_BLIND_FRAMES && !l.judged && !s->original) {
        const int w = snprintf(warn, wn, "nx: battle clock: %s: no frame judged in %u frames: the battle clock saw "
                               "no frame ends or no frame-limiter wait (is ff7_platform_window still called after "
                               "bgfx::frame?); late frames cannot boost", name, l.frames);
        if (w < 0 || (size_t)w >= wn) warn[0] = 0;
    }
    return r;
}
