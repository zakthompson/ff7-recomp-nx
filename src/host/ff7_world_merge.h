/*
 * ff7_world_merge.h - neighbouring pieces of an external world mesh as one draw (FF7_WORLDMESH_MERGE; S1c Task 30). Pure, header
 * only; the drawing is FFNx's (patches/ffnx/nx-0030: ff7/world/renderer.cpp). Tests: tests/nx/test_world_merge.c.
 *
 * At load the pieces are put in one order: texture (as the file first uses them, ff7_wm_number: of two surfaces at one depth the
 * later one in the file wins, and between two textures mostly still does), sides drawn (one or both), then place along a Morton curve, so that pieces
 * beside each other on the ground stand beside each other in the index buffer. The indices count from the start of the vertex
 * buffer, so any run of them is one draw with vertex base 0. A piece that must not change places (its texture lets something
 * through, it has none, its indices are broken) is "single": those come last, in file order.
 *
 * Each frame, for one copy of the world and one pass, ff7_wm_next walks the list and gives the runs to draw: pieces asked for, of one
 * group, and between them gaps of at most FF7_WM_GAP triangles nobody asked for. A gap costs its triangles' vertex work and shows
 * nothing new: it holds only pieces FFNx's own tests keep for that copy, which are out of the picture (clipped) or behind the
 * ground (depth), and which FFNx draws without the knobs.
 */
#ifndef FF7_WORLD_MERGE_H
#define FF7_WORLD_MERGE_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define FF7_WM_GAP 128u                /* triangles */
#define FF7_WM_CELL 8192.0f            /* the Morton curve's cells, units */

typedef struct {
    uint32_t material;                 /* which texture */
    int two_sided, single;
    float x, z;                        /* its middle */
    uint32_t first_vertex;             /* its vertices' place in the vertex buffer */
    const uint32_t *indices;           /* from its own first vertex */
    uint32_t count;
} ff7_wm_piece;
typedef struct {
    uint32_t piece;                    /* its number in the file's order */
    uint32_t first, count;             /* its indices in the sorted buffer */
    uint32_t group;                    /* equal: the same texture and sides */
    uint64_t key;
} ff7_wm_slot;

static inline uint32_t ff7_wm_spread(uint32_t v)   /* 12 bits to every other bit */
{
    uint32_t r = 0;
    for (int i = 0; i < 12; i++) r |= (v >> i & 1) << (2 * i);
    return r;
}
static inline uint32_t ff7_wm_cell(float at)       /* the map stands from 0 up; pieces may hang over */
{
    const float c = at / FF7_WM_CELL + 1024.0f;
    return c >= 0 && c < 4096.0f ? (uint32_t)c : 0;
}
static inline int ff7_wm_order(const void *a, const void *b)
{
    const ff7_wm_slot *x = (const ff7_wm_slot *)a, *y = (const ff7_wm_slot *)b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->piece < y->piece ? -1 : x->piece > y->piece;
}
/* The textures numbered in the order the pieces that may be joined first use them, whatever numbers came in (from 0, dense). */
static inline void ff7_wm_number(ff7_wm_piece *p, uint32_t n)
{
    uint32_t most = 0, next = 0;
    for (uint32_t i = 0; i < n; i++) if (p[i].material > most) most = p[i].material;
    uint32_t *to = (uint32_t *)calloc((size_t)most + 1, sizeof *to);
    if (!to) return;                   /* the numbers that came in: another order, nothing else */
    for (int singles = 0; singles < 2; singles++)
        for (uint32_t i = 0; i < n; i++) if (!p[i].single == !singles && !to[p[i].material]) to[p[i].material] = ++next;
    for (uint32_t i = 0; i < n; i++) p[i].material = to[p[i].material] - 1;
    free(to);
}
/* out: n slots. The return value: how many of them, from the front, may be joined; the rest are singles. */
static inline uint32_t ff7_wm_sort(ff7_wm_slot *out, const ff7_wm_piece *p, uint32_t n)
{
    uint32_t joinable = 0, first = 0;
    for (uint32_t i = 0; i < n; i++) {
        out[i].piece = i;
        out[i].count = p[i].count;
        out[i].group = p[i].material << 1 | (p[i].two_sided != 0);
        out[i].key = p[i].single ? UINT64_MAX : (uint64_t)out[i].group << 24 | ff7_wm_spread(ff7_wm_cell(p[i].x)) | (uint64_t)ff7_wm_spread(ff7_wm_cell(p[i].z)) << 1;
        joinable += !p[i].single;
    }
    if (n) qsort(out, n, sizeof *out, ff7_wm_order);
    for (uint32_t i = 0; i < n; i++) {
        out[i].first = first;
        first += out[i].count;
    }
    return joinable;
}
/* The sorted index buffer. The return value: its length. */
static inline uint32_t ff7_wm_indices(uint32_t *out, const ff7_wm_slot *s, const ff7_wm_piece *p, uint32_t n)
{
    uint32_t at = 0;
    for (uint32_t i = 0; i < n; i++) {
        const ff7_wm_piece *q = &p[s[i].piece];
        for (uint32_t k = 0; k < q->count; k++) out[at++] = q->indices[k] + q->first_vertex;
    }
    return at;
}

/* What a frame's tests say of one copy of a piece. */
enum { FF7_WM_KEPT = 1,                /* FFNx's own tests keep it */
       FF7_WM_PICTURE = 2, FF7_WM_SHADOW = 4 };
typedef struct {
    uint32_t slot;                     /* the first piece's */
    uint32_t first, count;             /* indices */
    uint32_t pieces, spare;            /* pieces asked for; triangles in its gaps */
} ff7_wm_range;

/* The next run of pieces with the bit `want`, from slot *at on. 0: no more. */
static inline int ff7_wm_next(const ff7_wm_slot *s, const uint8_t *use, uint32_t n, int want, uint32_t *at, ff7_wm_range *r)
{
    uint32_t i = *at;
    while (i < n && !((use[i] & want) && s[i].count)) i++;
    if (i == n) { *at = n; return 0; }
    r->slot = i;
    r->first = s[i].first;
    r->count = s[i].count;
    r->pieces = 1;
    r->spare = 0;
    uint32_t gap = 0;
    *at = i + 1;
    for (uint32_t k = i + 1; k < n && s[k].group == s[i].group && (use[k] & FF7_WM_KEPT); k++) {
        if (use[k] & want) {
            if (!s[k].count) continue;
            r->count = s[k].first + s[k].count - r->first;
            r->pieces++;
            r->spare += gap;
            gap = 0;
            *at = k + 1;
        } else if ((gap += s[k].count / 3) > FF7_WM_GAP) break;
    }
    return 1;
}

/* FF7_WORLDMESH_MERGE's text goes through ff7_wc_knob (ff7_world_cull.h). */
#endif
