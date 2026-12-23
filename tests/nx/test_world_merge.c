/* src/host/ff7_world_merge.h: the pieces of an external world mesh sorted by texture, sides and place, and neighbours drawn as
 * one range (FF7_WORLDMESH_MERGE, patches/ffnx/nx-0030). */
#include "ff7_world_merge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

/* ---- the sorted list ---- */
enum { MANY = 700 };
static int by_value(const void *a, const void *b)
{
    const uint32_t *x = a, *y = b;
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
static int test_sort(void)
{
    static ff7_wm_piece p[MANY];
    static ff7_wm_slot s[MANY];
    uint32_t vertices = 0, indices = 0, n3 = 0;
    for (uint32_t i = 0; i < MANY; i++) {
        ff7_wm_piece *q = &p[i];
        q->material = rand() % 40;
        q->two_sided = rand() % 9 == 0;
        q->x = (float)(rand() % 294912);
        q->z = (float)(rand() % 229376);
        q->first_vertex = vertices;
        const uint32_t v = 3 + rand() % 200;
        vertices += v;
        q->count = 3 * (rand() % 120);
        q->single = rand() % 10 == 0;
        if (q->single) q->count += rand() % 3;        /* a broken file */
        uint32_t *id = malloc((q->count + 1) * sizeof *id);
        for (uint32_t k = 0; k < q->count; k++) id[k] = rand() % v + (q->single && rand() % 50 == 0 ? v : 0);
        q->indices = id;
        indices += q->count;
    }
    const uint32_t joinable = ff7_wm_sort(s, p, MANY);
    uint32_t *out = malloc(indices * sizeof *out), singles = 0;
    CHECK(ff7_wm_indices(out, s, p, MANY) == indices, "the list's length");
    static uint8_t seen[MANY];
    uint32_t at = 0;
    for (uint32_t i = 0; i < MANY; i++) {
        const ff7_wm_piece *q = &p[s[i].piece];
        CHECK(!seen[s[i].piece]++, "piece %u is there twice", s[i].piece);
        CHECK(s[i].first == at && s[i].count == q->count, "slot %u starts at %u, not %u", i, s[i].first, at);
        at += s[i].count;
        CHECK(!!q->single == (i >= joinable), "singles come last");
        singles += q->single;
        for (uint32_t k = 0; k < q->count; k++) CHECK(out[s[i].first + k] == q->indices[k] + q->first_vertex, "index %u of piece %u", k, s[i].piece);
        if (i > 0 && i < joinable) {
            const ff7_wm_piece *o = &p[s[i - 1].piece];
            CHECK(o->material < q->material || (o->material == q->material && o->two_sided <= q->two_sided), "texture, then sides");
        }
        if (i > joinable) CHECK(s[i].piece > s[i - 1].piece, "singles stay in file order");
        CHECK(i == 0 || i >= joinable || (s[i].group == s[i - 1].group) == (q->material == p[s[i - 1].piece].material && !q->two_sided == !p[s[i - 1].piece].two_sided), "the group");
    }
    CHECK(singles == MANY - joinable && at == indices, "%u singles", singles);
    /* every triangle of the whole pieces once: the two lists as sets */
    uint32_t *a = malloc(indices * sizeof *a), *b = malloc(indices * sizeof *b);
    for (uint32_t i = 0; i < MANY; i++) if (!p[i].single) for (uint32_t k = 0; k < p[i].count; k++) a[n3++] = p[i].indices[k] + p[i].first_vertex;
    CHECK(n3 == s[joinable - 1].first + s[joinable - 1].count, "the joinable part is one piece of the list");
    memcpy(b, out, n3 * sizeof *b);
    qsort(a, n3 / 3, 12, by_value);
    qsort(b, n3 / 3, 12, by_value);
    CHECK(memcmp(a, b, n3 * sizeof *a) == 0, "the triangles are the file's");
    /* the order is a function of the pieces only, and equal ones stay in file order */
    ff7_wm_piece same[4] = { { .material = 1, .x = 5, .z = 5 }, { .material = 1, .x = 5, .z = 5 }, { .material = 0, .x = 9, .z = 9 }, { .material = 1, .x = 5, .z = 5 } };
    ff7_wm_slot t[4];
    CHECK(ff7_wm_sort(t, same, 4) == 4 && t[0].piece == 2 && t[1].piece == 0 && t[2].piece == 1 && t[3].piece == 3, "equal keys");
    /* place: neighbours on the ground are neighbours in the list */
    ff7_wm_piece square[16];
    ff7_wm_slot u[16];
    memset(square, 0, sizeof square);
    for (int i = 0; i < 16; i++) { square[i].x = (float)(i % 4 * 8192 + 4096); square[i].z = (float)(i / 4 * 8192 + 4096); }
    ff7_wm_sort(u, square, 16);
    for (int q = 0; q < 4; q++) {
        const int cx = u[4 * q].piece % 4 / 2, cz = u[4 * q].piece / 4 / 2;
        for (int k = 1; k < 4; k++) CHECK((int)(u[4 * q + k].piece % 4 / 2) == cx && (int)(u[4 * q + k].piece / 4 / 2) == cz, "a block of four stays together");
    }
    /* places that are none */
    ff7_wm_piece odd[3] = { { .x = NAN, .z = INFINITY }, { .x = -1e30f, .z = 1e30f }, { .x = -5000, .z = 0 } };
    CHECK(ff7_wm_sort(u, odd, 3) == 3, "no place");
    CHECK(ff7_wm_sort(u, odd, 0) == 0, "nothing");
    return 0;
}

/* ---- the joining rule ---- */
enum { K = FF7_WM_KEPT, P = FF7_WM_KEPT | FF7_WM_PICTURE, S = FF7_WM_KEPT | FF7_WM_SHADOW };
static uint32_t walk(const ff7_wm_slot *s, const uint8_t *use, uint32_t n, int want, ff7_wm_range *r, uint32_t most)
{
    uint32_t at = 0, k = 0;
    while (k < most && ff7_wm_next(s, use, n, want, &at, &r[k])) k++;
    return k;
}
static void slots(ff7_wm_slot *s, const uint32_t *triangles, const uint32_t *group, uint32_t n)
{
    uint32_t first = 0;
    for (uint32_t i = 0; i < n; i++) {
        s[i] = (ff7_wm_slot){ .piece = i, .first = first, .count = 3 * triangles[i], .group = group[i] };
        first += s[i].count;
    }
}
static int test_join(void)
{
    ff7_wm_slot s[8];
    ff7_wm_range r[8];
    const uint32_t one[8] = { 10, 20, 30, 40, 50, 60, 70, 80 }, same[8] = { 0 };
    slots(s, one, same, 8);
    const uint8_t all[8] = { P, P, P, P, P, P, P, P }, none[8] = { K, K, 0, K, S, S, K, K };
    CHECK(walk(s, all, 8, FF7_WM_PICTURE, r, 8) == 1 && r[0].first == 0 && r[0].count == 3 * 360 && r[0].pieces == 8 && r[0].spare == 0, "all of one texture: one draw");
    CHECK(walk(s, none, 8, FF7_WM_PICTURE, r, 8) == 0, "nothing in the picture: no draw");
    CHECK(walk(s, none, 8, FF7_WM_SHADOW, r, 8) == 1 && r[0].first == 3 * 100 && r[0].count == 3 * 110, "the shadow map's own pieces");
    CHECK(walk(s, all, 0, FF7_WM_PICTURE, r, 8) == 0, "an empty list");
    /* seams of texture or sides */
    const uint32_t two[8] = { 0, 0, 0, 1, 1, 2, 2, 2 };
    slots(s, one, two, 8);
    CHECK(walk(s, all, 8, FF7_WM_PICTURE, r, 8) == 3 && r[0].count == 3 * 60 && r[1].first == 3 * 60 && r[1].count == 3 * 90 && r[2].count == 3 * 210, "no draw over a seam");
    CHECK(r[0].slot == 0 && r[1].slot == 3 && r[2].slot == 5, "the slot a range starts at");
    /* a gap: pieces FFNx's tests keep, up to 128 triangles in all; it never starts or ends a range */
    slots(s, one, same, 8);
    const uint8_t gap[8] = { K, P, K, K, P, K, K, K };
    CHECK(walk(s, gap, 8, FF7_WM_PICTURE, r, 8) == 1 && r[0].first == 3 * 10 && r[0].count == 3 * 140 && r[0].pieces == 2 && r[0].spare == 70, "a gap of 70 triangles is drawn over");
    const uint8_t wide[8] = { P, K, K, K, K, P, K, P };
    CHECK(walk(s, wide, 8, FF7_WM_PICTURE, r, 8) == 2 && r[0].count == 3 * 10 && r[1].first == 3 * 150 && r[1].count == 3 * 210, "one of 140 is not, one of 70 is");
    const uint32_t edge[8] = { 5, 64, 64, 5, 64, 65, 5, 1 };
    slots(s, edge, same, 8);
    const uint8_t exact[8] = { P, K, K, P, K, K, P, 0 };
    CHECK(walk(s, exact, 8, FF7_WM_PICTURE, r, 8) == 2 && r[0].count == 3 * 138 && r[0].spare == 128 && r[1].first == 3 * 267 && r[1].count == 15, "128 is, 129 is not");
    const uint8_t gone[8] = { P, K, 0, P, P, 0, P, P };
    CHECK(walk(s, gone, 8, FF7_WM_PICTURE, r, 8) == 3 && r[0].count == 15 && r[1].first == 3 * 133 && r[1].count == 3 * 69 && r[2].first == 3 * 267, "a piece FFNx's tests drop is in no gap");
    const uint8_t shadow[8] = { P, S, P, S, S, P, P, P };
    CHECK(walk(s, shadow, 8, FF7_WM_PICTURE, r, 8) == 1 && r[0].spare == 133, "a gap may hold what the other pass draws");
    /* pieces without a triangle make no draw of their own */
    const uint32_t empty[8] = { 0, 0, 7, 0, 0, 0, 0, 0 };
    slots(s, empty, same, 8);
    CHECK(walk(s, all, 8, FF7_WM_PICTURE, r, 8) == 1 && r[0].count == 21, "empty pieces");
    slots(s, same, same, 8);
    CHECK(walk(s, all, 8, FF7_WM_PICTURE, r, 8) == 0, "only empty pieces");
    return 0;
}
/* Against the rule said another way, over random lists. */
static int test_join_random(void)
{
    enum { N = 60 };
    static ff7_wm_slot s[N];
    static ff7_wm_range r[N];
    uint32_t joined = 0, gaps = 0;
    for (int c = 0; c < 20000; c++) {
        uint32_t tri[N], group[N], g = 0;
        uint8_t use[N];
        const int often = 1 + rand() % 9;
        for (int i = 0; i < N; i++) {
            tri[i] = rand() % 4 ? 1 + rand() % 90 : rand() % 3;
            g += rand() % 12 == 0;
            group[i] = g;
            use[i] = rand() % 10 < often ? P : rand() % 5 ? K : 0;
            if (use[i] && rand() % 3 == 0) use[i] |= FF7_WM_SHADOW;
        }
        slots(s, tri, group, N);
        for (int want = FF7_WM_PICTURE; want <= FF7_WM_SHADOW; want *= 2) {
            const uint32_t n = walk(s, use, N, want, r, N);
            uint8_t drawn[N] = { 0 };
            for (uint32_t k = 0; k < n; k++) {
                uint32_t i = r[k].slot, sum = 0, pieces = 0, spare = 0;
                CHECK(k == 0 || r[k].first >= r[k - 1].first + r[k - 1].count, "ranges in order");
                CHECK(s[i].first == r[k].first && (use[i] & want), "a range starts with a piece asked for");
                uint32_t since = 0;
                for (; i < N && sum < r[k].count; i++) {
                    CHECK(group[i] == group[r[k].slot], "one texture, one kind of sides");
                    CHECK(use[i] & FF7_WM_KEPT, "nothing FFNx drops");
                    sum += s[i].count;
                    drawn[i]++;
                    if ((use[i] & want) && tri[i]) { pieces++; since = 0; } else { spare += tri[i]; since += tri[i]; CHECK(since <= FF7_WM_GAP, "a gap of %u", since); }
                }
                CHECK(sum == r[k].count && since == 0 && spare == r[k].spare && pieces == r[k].pieces, "a range ends with a piece asked for");
                joined += pieces > 1;
                gaps += spare > 0;
                /* and it could not have gone on */
                uint32_t skip = 0;
                for (; i < N && group[i] == group[r[k].slot] && (use[i] & FF7_WM_KEPT) && !((use[i] & want) && tri[i]); i++) skip += tri[i];
                CHECK(i == N || group[i] != group[r[k].slot] || !(use[i] & FF7_WM_KEPT) || skip > FF7_WM_GAP, "a neighbour was left out");
            }
            for (int i = 0; i < N; i++) if ((use[i] & want) && tri[i]) CHECK(drawn[i] == 1, "piece %d is drawn %d times", i, drawn[i]);
        }
    }
    CHECK(joined > 10000 && gaps > 5000, "too little joined to say anything");
    return 0;
}

/* The textures' numbers: by first use in the file, and nothing else changes: the same pieces together, as many draws. */
static int test_number(void)
{
    enum { N = 400 };
    static ff7_wm_piece a[N], b[N];
    static ff7_wm_slot sa[N], sb[N];
    static const uint32_t none[1];
    for (int t = 0; t < 300; t++) {
        for (uint32_t i = 0; i < N; i++) {
            a[i] = (ff7_wm_piece){ .material = (uint32_t)(rand() % 30), .two_sided = rand() % 9 == 0, .single = rand() % 10 == 0,
                                   .x = (float)(rand() % 294912), .z = (float)(rand() % 229376), .indices = none, .count = 3u * (uint32_t)(rand() % 60) };
            b[i] = a[i];
        }
        ff7_wm_number(b, N);
        uint32_t seen = 0;
        for (uint32_t i = 0; i < N; i++) {
            for (uint32_t k = 0; k < i; k++) CHECK((a[i].material == a[k].material) == (b[i].material == b[k].material), "one number for one texture");
            if (b[i].single) continue;
            CHECK(b[i].material <= seen, "piece %u has texture %u, only %u came before", i, b[i].material, seen);
            seen += b[i].material == seen;
        }
        const uint32_t joinable = ff7_wm_sort(sa, a, N);
        CHECK(ff7_wm_sort(sb, b, N) == joinable, "as many may be joined");
        uint8_t ua[N], ub[N], use[N];
        for (uint32_t i = 0; i < N; i++) use[i] = rand() % 4 ? FF7_WM_KEPT | (rand() % 3 ? FF7_WM_PICTURE : 0) : 0;
        for (uint32_t i = 0; i < N; i++) { ua[i] = use[sa[i].piece]; ub[i] = use[sb[i].piece]; }
        uint32_t at = 0, draws[2] = { 0, 0 };
        uint64_t sum[2] = { 0, 0 };
        ff7_wm_range r;
        while (ff7_wm_next(sa, ua, joinable, FF7_WM_PICTURE, &at, &r)) draws[0]++, sum[0] += r.count;
        at = 0;
        while (ff7_wm_next(sb, ub, joinable, FF7_WM_PICTURE, &at, &r)) draws[1]++, sum[1] += r.count;
        CHECK(draws[0] == draws[1] && sum[0] == sum[1], "%u draws of %llu indices, before %u of %llu", draws[1], (unsigned long long)sum[1], draws[0], (unsigned long long)sum[0]);
        /* a road (a texture first used later in the file) laid on its ground comes after it */
        for (uint32_t i = 1; i < joinable; i++) CHECK(b[sb[i].piece].material >= b[sb[i - 1].piece].material, "the file's order of textures");
    }
    return 0;
}

int main(void)
{
    srand(30);
    if (test_sort() || test_join() || test_join_random() || test_number()) return 1;
    printf("test_world_merge: ok (%d checks)\n", g_checks);
    return 0;
}
