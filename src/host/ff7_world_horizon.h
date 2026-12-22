/*
 * ff7_world_horizon.h - which pieces of an external world mesh are behind the world's bend (FF7_WORLDMESH_HORIZON; S1c
 * Task 29). Pure arithmetic, header only, beside ff7_world_cull.h; the drawing is FFNx's (patches/ffnx/nx-0029:
 * ff7/world/renderer.cpp). Tests: tests/nx/test_world_horizon.c. For the picture only: the shadow map is not bent.
 *
 * A piece is dropped only when every pixel it could cover is certainly covered by nearer ground. The steps of the proof:
 *
 * 1. The bend, undone. FFNx's vertex shaders take a view-space point (x, y down, z ahead) to polar coordinates round the
 *    planet's centre, R = 250,000 straight under the camera along the CAMERA's own y axis: angle a = |(x, z)| / R,
 *    radius R exp(-y / R), heading (x, z) / |(x, z)| kept. For a < pi this has one inverse, so a sight line, which is
 *    straight in the picture, can be followed as a curve through the world as it was before the bend.
 * 2. The ground covers the whole map (ff7_wh_cover below looks) and the camera is above it. So a sight line that gets
 *    under the lowest ground has gone through the ground on the way, and through the front of it: what lies further
 *    along that line is not seen.
 * 3. One heading. Let c be the world's up axis times -1 in view space, cp = c_y, and k(heading) = c_x sin f + c_z cos f, so a
 *    point's height over the camera is -(cp y + k R a). With H the camera's height over the lowest ground, the sight line
 *    whose slope down is t = tan(depression) is under the lowest ground at the angle a when
 *        cos a + t sin a >= exp((H / R - k a) / cp),
 *    and once that holds at an angle b it holds for every steeper line. So for ANY b the line t(b) = (exp((H / R - k b) / cp)
 *    - cos b) / sin b is a sure one: whatever is on it or under it past b is hidden. The best b is where t(b) is
 *    smallest (the horizon); an inexact b costs a little and is just as safe. At an angle a past b the line is
 *        W(a) = H - k R a + cp R -ln(cos a + t sin a)
 *    over the lowest ground: a point there, no more than W(a) over the lowest ground, is hidden.
 * 4. A cell of headings. The condition of step 3 is weakest at the cell's smallest k and W is smallest at its largest, so t
 *    is taken with the first and W with the second: the result holds for each heading in the cell, with no step between them.
 * 5. Between two distances of the table. W is convex in a (-ln cos is), so the line through two neighbouring values, carried
 *    on past the second, is never over it. And as W(b) <= 0, W rises wherever it is above 0: past a distance where it
 *    is enough for a piece it stays enough.
 * 6. A box. Every point of it is at least as far as the nearest point of its shadow on the view's (x, z) plane, no higher
 *    than its top, and in the headings its corners span. If W at that nearest distance is over its top in every cell of
 *    those headings, each point is hidden by steps 3 to 5. Headings outside the picture need no look (the bend keeps them).
 * 7. Triangles are flat between their bent corners. Undone, a point of such a triangle is off the unbent one by at most
 *    (1/2)(M / R)(rho / s)^2, rho the radius of the bent corners' smallest circle (<= longest edge x s / sqrt 3), M the inverse
 *    bend's largest second derivative: 1.86 for a <= 1.5. With room for s changing over a triangle of up to 25,000 units (1.23)
 *    that is under 0.4 edge^2 / R (FF7_WH_FLAT). The lowest ground is taken lower by it, and a box larger. A triangle with a
 *    longer edge is not ground, and its piece is always kept.
 * 8. A GPU's sine and cosine may be off by 2^-11 (Vulkan's allowance): R s x 2^-11 each way, undone at most 1.504 times
 *    that at a <= 1.5 and 1.12 times where the ground hides (a <= 0.8). 268 units for a box, 200 for the ground.
 * 9. The ground of step 2 must be drawn: b is held to where the ground is sure to pass FFNx's own three tests and to be on
 *    one of the nine copies (ff7_wh_reach); and pieces the test drops are never the ones that hide, as those are met first.
 *
 * 10. Ground that lets light through (a texture with holes, no texture, a triangle too long for step 7) cannot hide. Where such a
 *    shape has no other ground at its place it is a hole: the headings it spans, as far as the horizon, hide nothing.
 *
 * What the proof takes for granted: the camera is above the ground (inside a hill, whose far side is not drawn from inside,
 * scraps of far land show today and are dropped), and holes narrower than the samples are not looked for.
 */
#ifndef FF7_WORLD_HORIZON_H
#define FF7_WORLD_HORIZON_H
#include "ff7_world_cull.h"

#define FF7_WH_WORLD_X 294912.0f
#define FF7_WH_WORLD_Z 229376.0f
#define FF7_WH_EDGE 25000.0f           /* step 7 */
#define FF7_WH_FLAT (0.4f / FF7_WC_RADIUS)
#define FF7_WH_PAD_BOX 268.0f          /* step 8, with 4 units for rounding */
#define FF7_WH_PAD_GROUND 200.0f
#define FF7_WH_ANGLE_MAX 1.5f          /* steps 7 and 8: a piece that reaches further is kept */
#define FF7_WH_HIDE_MAX 0.7f           /* the furthest angle at which ground hides */
#define FF7_WH_BIG 1.0e9f

/* ---- the ground, looked at once at load ---- */
enum { FF7_WH_HOLES = 32 };
typedef struct {
    float lowest, highest;             /* the lowest ground less step 7's and 8's room; the highest point of any piece */
    float half;                        /* the longest half side, level, of a piece that is ground */
    int covers;                        /* 0: no test */
    int holes;                         /* step 10 */
    ff7_wc_bounds hole[FF7_WH_HOLES];
} ff7_wh_ground;

/* The mesh seen along a direction: straight down, or tilted by 45 degrees (dx or dz = 1 or -1), so that a cliff without its
 * wall is found as well as a missing piece. A closed ground meets each such line from the front at least once. */
enum { FF7_WH_COVER_X = 576, FF7_WH_COVER_Z = 448, FF7_WH_COVER_WAYS = 5, FF7_WH_COVER_PART = 32 };   /* a sample every 512 units */
typedef struct {
    float dx, dz;
    double x0, z0, sx, sz;             /* the first sample, and from one to the next */
    int nx, nz, part;
    uint8_t hit[FF7_WH_COVER_X * FF7_WH_COVER_Z];
} ff7_wh_cover;

/* part: the whole map (NULL), or 32 x 32 samples over the place of one box. */
static inline void ff7_wh_cover_start(ff7_wh_cover *c, int way, const ff7_wc_bounds *part)
{
    static const float d[FF7_WH_COVER_WAYS][2] = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    c->dx = d[way][0];
    c->dz = d[way][1];
    c->part = part != NULL;
    c->nx = part ? FF7_WH_COVER_PART : FF7_WH_COVER_X;
    c->nz = part ? FF7_WH_COVER_PART : FF7_WH_COVER_Z;
    c->sx = c->sz = FF7_WH_WORLD_X / FF7_WH_COVER_X;
    c->x0 = c->z0 = 0;
    if (part) {
        const double ax = c->dx * part->min[1], bx = c->dx * part->max[1], az = c->dz * part->min[1], bz = c->dz * part->max[1];
        c->x0 = part->min[0] + fmin(ax, bx);
        c->z0 = part->min[2] + fmin(az, bz);
        c->sx = fmax(part->max[0] + fmax(ax, bx) - c->x0, 1.0) / c->nx;
        c->sz = fmax(part->max[2] + fmax(az, bz) - c->z0, 1.0) / c->nz;
    }
    c->x0 += 0.4871 * c->sx;           /* off the round numbers meshes are made of */
    c->z0 += 0.5143 * c->sz;
    memset(c->hit, 0, (size_t)c->nx * c->nz);
}
/* The longest edge, squared. */
static inline float ff7_wh_edge2(const float a[3], const float b[3], const float c[3])
{
    float m = 0;
    const float *p[4] = { a, b, c, a };
    for (int i = 0; i < 3; i++) {
        const float d[3] = { p[i + 1][0] - p[i][0], p[i + 1][1] - p[i][1], p[i + 1][2] - p[i][2] }, l = ff7_wc_dot(d, d);
        if (l > m) m = l;
    }
    return m;
}
/* One triangle, vertex space (y up). sides: 1 the front only, 2 both. The front is the side FFNx draws with its back faces
 * culled: x cross z of the edges is positive seen from above. */
static inline void ff7_wh_cover_add(ff7_wh_cover *c, const float a[3], const float b[3], const float d[3], int sides)
{
    double x[3], z[3], turn_x = 0, turn_z = 0;
    const float *p[3] = { a, b, d };
    if (c->part) {                     /* the copy of the world that is nearest to the part */
        turn_x = FF7_WH_WORLD_X * rint((c->x0 + 0.5 * c->nx * c->sx - a[0]) / FF7_WH_WORLD_X);
        turn_z = FF7_WH_WORLD_Z * rint((c->z0 + 0.5 * c->nz * c->sz - a[2]) / FF7_WH_WORLD_Z);
    }
    for (int i = 0; i < 3; i++) {      /* in samples */
        x[i] = ((double)p[i][0] + c->dx * p[i][1] + turn_x - c->x0) / c->sx;
        z[i] = ((double)p[i][2] + c->dz * p[i][1] + turn_z - c->z0) / c->sz;
    }
    double area = (x[1] - x[0]) * (z[2] - z[0]) - (z[1] - z[0]) * (x[2] - x[0]);
    if (!(area > 0) && !(sides == 2 && area < 0)) return;
    double x0 = fmin(x[0], fmin(x[1], x[2])), x1 = fmax(x[0], fmax(x[1], x[2]));
    double z0 = fmin(z[0], fmin(z[1], z[2])), z1 = fmax(z[0], fmax(z[1], z[2]));
    if (!((x1 - x0) * c->sx < FF7_WH_WORLD_X) || !((z1 - z0) * c->sz < FF7_WH_WORLD_Z)) return;
    if (c->part) {
        x0 = fmax(x0, 0);
        z0 = fmax(z0, 0);
        x1 = fmin(x1, c->nx - 1);
        z1 = fmin(z1, c->nz - 1);
    } else if (fabs(x0) > 1e6 || fabs(z0) > 1e6) return;
    /* the three edges' distances, in areas, stepped along x; a hair outside counts as in */
    const double side = area > 0 ? 1 : -1, hair = -1e-6 * area * side;
    double ex[3], ez[3];
    for (int k = 0; k < 3; k++) {
        ex[k] = side * (x[(k + 1) % 3] - x[k]);
        ez[k] = side * (z[(k + 1) % 3] - z[k]);
    }
    const int i0 = (int)ceil(x0), i1 = (int)floor(x1), j0 = (int)ceil(z0), j1 = (int)floor(z1);
    for (int j = j0; j <= j1; j++) {
        double e0 = ex[0] * (j - z[0]) - ez[0] * (i0 - x[0]), e1 = ex[1] * (j - z[1]) - ez[1] * (i0 - x[1]), e2 = ex[2] * (j - z[2]) - ez[2] * (i0 - x[2]);
        uint8_t *row = c->hit + (size_t)(((j % c->nz) + c->nz) % c->nz) * c->nx;
        for (int i = i0; i <= i1; i++, e0 -= ez[0], e1 -= ez[1], e2 -= ez[2])
            if (e0 >= hair && e1 >= hair && e2 >= hair) row[i >= 0 && i < c->nx ? i : ((i % c->nx) + c->nx) % c->nx] = 1;
    }
}
/* Can a box have a part of itself in that place? Its shadow along the way it is looked at, any copy of the world. */
static inline int ff7_wh_cover_near(const ff7_wh_cover *c, const ff7_wc_bounds *b)
{
    const float up[2] = { c->dx, c->dz };
    const double at[2] = { c->x0, c->z0 }, size[2] = { c->nx * c->sx, c->nz * c->sz };
    for (int k = 0; k < 2; k++) {
        const double world = k ? FF7_WH_WORLD_Z : FF7_WH_WORLD_X, lo = b->min[2 * k] + fmin(up[k] * b->min[1], up[k] * b->max[1]), hi = b->max[2 * k] + fmax(up[k] * b->min[1], up[k] * b->max[1]);
        const double apart = 0.5 * (lo + hi) - at[k] - 0.5 * size[k];
        if (fabs(apart - world * rint(apart / world)) > 0.5 * (hi - lo + size[k]) + 1.0) return 0;
    }
    return 1;
}
static inline int ff7_wh_cover_missing(const ff7_wh_cover *c)
{
    int n = 0;
    for (int i = 0; i < c->nx * c->nz; i++) n += !c->hit[i];
    return n;
}

/* ---- once a frame ---- */
enum { FF7_WH_CELLS = 64, FF7_WH_ROWS = 160 };
#define FF7_WH_STEP 2048.0f
typedef struct {
    int on;
    float lowest, tall;                /* vertex space; no table for a piece more than `tall` over the lowest ground */
    float v0, per_v;                   /* cell = (x / z - v0) * per_v */
    float w[FF7_WH_CELLS][FF7_WH_ROWS];   /* W at the distance row * step; -BIG: nothing is hidden there */
} ff7_wh_table;

/* Step 9: how far from the camera, level, ground is sure to be drawn. eye, player: world x and z; drop: the camera's
 * height over the lowest ground, tall: the highest ground's over it; tilt: the largest k. 0: nowhere. */
static inline float ff7_wh_reach(const float eye[2], const float player[2], float half, float drop, float tall, float cp, float tilt)
{
    float r = FF7_WH_HIDE_MAX * FF7_WC_RADIUS;                                    /* x and z of the view: 175,000 */
    const float ex = eye[0] - player[0], ez = eye[1] - player[1];
    const float limit[6] = {
        275000.0f - sqrtf(ex * ex + ez * ez) - 1.5f * half,                       /* FFNx's distance from the player */
        eye[0] + FF7_WH_WORLD_X, 2 * FF7_WH_WORLD_X - eye[0],                     /* the nine copies */
        eye[1] + FF7_WH_WORLD_Z, 2 * FF7_WH_WORLD_Z - eye[1],
        tilt > 1e-3f ? (cp * 174000.0f - drop - tall) / tilt : r,                 /* y of the view: 175,000 */
    };
    for (int i = 0; i < 6; i++) {
        if (!(limit[i] > 0)) return 0;                                            /* also for what is not a number */
        if (limit[i] < r) r = limit[i];
    }
    return r;
}

/* The box's nearest point to the camera, level: no nearer than it reaches along the line to its centre. */
static inline float ff7_wh_near(const ff7_wc_box *q, float pad)
{
    const float x = q->c[0], z = q->c[2], d = sqrtf(x * x + z * z), nx = x / d, nz = z / d;
    return d - pad - fabsf(q->a[0][0] * nx + q->a[0][2] * nz) - fabsf(q->a[1][0] * nx + q->a[1][2] * nz) - fabsf(q->a[2][0] * nx + q->a[2][2] * nz);
}
/* The cells its corners span, *i0 to *i1 (none: *i0 > *i1). 0: part of it is beside or behind the camera. */
static inline int ff7_wh_cells(const ff7_wh_table *t, const ff7_wc_box *q, float pad, int *i0, int *i1)
{
    float lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < 8; i++) {
        const float s0 = i & 1 ? 1.0f : -1.0f, s1 = i & 2 ? 1.0f : -1.0f, s2 = i & 4 ? 1.0f : -1.0f;
        const float px = q->c[0] + s0 * q->a[0][0] + s1 * q->a[1][0] + s2 * q->a[2][0], pz = q->c[2] + s0 * q->a[0][2] + s1 * q->a[1][2] + s2 * q->a[2][2];
        if (!(pz > 2 * pad)) return 0;
        const float l = (px - pad) / (px > pad ? pz + pad : pz - pad), h = (px + pad) / (px > -pad ? pz - pad : pz + pad);
        if (l < lo) lo = l;
        if (h > hi) hi = h;
    }
    lo = (lo - t->v0) * t->per_v - 0.001f;
    hi = (hi - t->v0) * t->per_v + 0.001f;
    *i0 = !(lo > 0) ? 0 : lo < FF7_WH_CELLS ? (int)lo : FF7_WH_CELLS;
    *i1 = hi < 0 ? -1 : hi < FF7_WH_CELLS ? (int)hi : FF7_WH_CELLS - 1;
    return 1;
}

/* Why there is no table this frame, so that every piece is drawn. */
enum {
    FF7_WH_MADE,                       /* there is one */
    FF7_WH_NO_GROUND,                  /* said once by the look at the ground, when the mesh is loaded */
    FF7_WH_ALPHA,                      /* the caller's to find: what the ground's textures hide is not known then */
    FF7_WH_NO_BEND, FF7_WH_NOT_A_TURN, FF7_WH_STEEP, FF7_WH_UNDER, FF7_WH_TALL, FF7_WH_SIDES, FF7_WH_WIDTH, FF7_WH_REACH,
    FF7_WH_REASONS
};
static inline const char *ff7_wh_reason(int why)
{
    switch (why) {
    case FF7_WH_MADE: return "in use";
    case FF7_WH_NO_GROUND: return "the ground does not cover the map";
    case FF7_WH_ALPHA: return "the ground is drawn with an alpha test, or its alpha is changed";
    case FF7_WH_NO_BEND: return "the world is not bent, or not by the radius of 250,000 the test is made for";
    case FF7_WH_NOT_A_TURN: return "the view matrix is not a plain turn (a scale, a slant, or no numbers)";
    case FF7_WH_STEEP: return "the camera looks straight down or is upside down";
    case FF7_WH_UNDER: return "the camera is not above the lowest ground";
    case FF7_WH_TALL: return "the mesh is too tall, or its height is not known";
    case FF7_WH_SIDES: return "the picture's left and right sides do not go through the camera's own axis";
    case FF7_WH_WIDTH: return "the picture has no width, or is almost half way round";
    case FF7_WH_REACH: return "no ground is near enough to the camera and the player to be drawn for sure";
    }
    return "for a reason without a name";
}
/* 1: say it now, which happens once for each reason and once for the first use; *said is set to 0 at each load. */
static inline int ff7_wh_say(uint32_t *said, int why)
{
    if (why == FF7_WH_NO_GROUND || (*said >> why & 1)) return 0;
    *said |= 1u << why;
    return 1;
}

/* world_view: the middle copy's matrix, whose vertices stand where the world has them (but for their height); v: the picture;
 * player: world x and z. The return value: FF7_WH_MADE, or why not. */
static inline int ff7_wh_table_init(ff7_wh_table *t, const ff7_wh_ground *g, const ff7_wc_view *v, const float world_view[16], const float player[2])
{
    t->on = 0;
    if (!g->covers) return FF7_WH_NO_GROUND;
    if (v->radius != FF7_WC_RADIUS) return FF7_WH_NO_BEND;
    const float *m = world_view, c[3] = { -m[4], -m[5], -m[6] };   /* the world's down, in the view */
    for (int i = 0; i < 3; i++) {                                 /* a turn, no scale */
        if (!(fabsf(ff7_wc_dot(m + 4 * i, m + 4 * i) - 1.0f) < 2e-3f)) return FF7_WH_NOT_A_TURN;
        if (!(fabsf(ff7_wc_dot(m + 4 * i, m + 4 * ((i + 1) % 3))) < 1e-3f)) return FF7_WH_NOT_A_TURN;
    }
    const float cp = c[1];
    if (!(cp > 0.05f)) return FF7_WH_STEEP;
    /* the camera in vertex space: -T times the turn's inverse */
    float eye[3];
    for (int i = 0; i < 3; i++) eye[i] = -ff7_wc_dot(m + 4 * i, m + 12);
    const float drop = eye[1] - g->lowest, tall = g->highest - g->lowest;
    if (!(drop > 0)) return FF7_WH_UNDER;
    if (!(tall < 1.0e6f)) return FF7_WH_TALL;
    /* the headings in the picture: its left and right sides, both through the camera's own y axis */
    float lo = -INFINITY, hi = INFINITY;
    for (int i = 0; i < 2; i++) {
        const ff7_wc_plane *p = &v->p[i];
        if (!p->axis || p->n[0] == 0) return FF7_WH_SIDES;
        const float e = -p->n[2] / p->n[0];
        if (p->n[0] > 0) { if (e > lo) lo = e; } else if (e < hi) hi = e;
    }
    if (!(hi > lo) || !(hi - lo < 20.0f)) return FF7_WH_WIDTH;
    const float room = 0.002f * (hi - lo);
    lo -= room;
    hi += room;
    const float tilt = sqrtf(c[0] * c[0] + c[2] * c[2]);
    const float eye_xz[2] = { eye[0], eye[2] };
    const float bmax = ff7_wh_reach(eye_xz, player, g->half, drop, tall, cp, tilt) / FF7_WC_RADIUS;
    if (!(bmax > 0.02f)) return FF7_WH_REACH;

    t->lowest = g->lowest;
    t->tall = tall + 2 * FF7_WH_PAD_BOX;
    t->v0 = lo;
    t->per_v = FF7_WH_CELLS / (hi - lo);
    float sina[FF7_WH_ROWS], cosa[FF7_WH_ROWS];
    for (int j = 0; j < FF7_WH_ROWS; j++) {
        sina[j] = sinf(j * (FF7_WH_STEP / FF7_WC_RADIUS));
        cosa[j] = cosf(j * (FF7_WH_STEP / FF7_WC_RADIUS));
    }
    const float eta = drop / FF7_WC_RADIUS;
    float b = sqrtf(2 * eta), hides[FF7_WH_CELLS];
    float ka = 0;
    for (int i = 0; i <= FF7_WH_CELLS; i++) {
        const float x = lo + i / t->per_v, l = 1.0f / sqrtf(1.0f + x * x), kb = (c[0] * x + c[2]) * l;
        if (i > 0) {
            float kmin = ka < kb ? ka : kb, kmax = ka < kb ? kb : ka;
            /* the heading the world tilts to is in the cell: k is largest there */
            if (c[2] > 0) {
                const float peak = c[0] / c[2];
                if (peak >= x - 1.0f / t->per_v && peak <= x) kmax = tilt;
            } else kmax = tilt;   /* tilted back: no picture has it, any bound does */
            kmin -= 1e-6f;
            kmax += 1e-6f;
            /* the line that hides most: b towards where t(b) is smallest, then t for the b it is */
            float tl = 0;
            for (int n = 0; n < 4; n++) {
                if (!(b > 0.02f)) b = 0.02f;
                if (!(b < bmax)) b = bmax;
                tl = (expf((eta - kmin * b) / cp) - cosf(b)) / sinf(b);
                if (n < 3) b = atanf(tl) + atanf(kmin / cp);
            }
            hides[i - 1] = b * FF7_WC_RADIUS;
            float *w = t->w[i - 1];
            int j = 0;
            for (; j < FF7_WH_ROWS && j * (FF7_WH_STEP / FF7_WC_RADIUS) < b; j++) w[j] = -FF7_WH_BIG;
            for (; j < FF7_WH_ROWS; j++) {
                const float u = cosa[j] + tl * sina[j];
                w[j] = u > 0.02f ? drop - kmax * (j * FF7_WH_STEP) - cp * FF7_WC_RADIUS * logf(u) : FF7_WH_BIG;
                if (w[j] > t->tall) break;   /* and further on */
            }
            for (; j < FF7_WH_ROWS; j++) w[j] = FF7_WH_BIG;
        }
        ka = kb;
    }
    for (int h = 0; h < g->holes; h++)
        for (int copy = 0; copy < 9; copy++) {   /* step 10: a sight line may go under the ground through it */
            float place[16];
            const float dx = (copy / 3 - 1) * FF7_WH_WORLD_X, dz = (copy % 3 - 1) * FF7_WH_WORLD_Z;
            memcpy(place, m, sizeof place);
            for (int j = 0; j < 3; j++) place[12 + j] += dx * m[j] + dz * m[8 + j];
            ff7_wc_box q;
            ff7_wc_place(&q, &g->hole[h], place);
            const float at = ff7_wh_near(&q, FF7_WH_PAD_BOX);
            int i0 = 0, i1 = FF7_WH_CELLS - 1;
            if (q.c[2] + q.h + FF7_WH_PAD_BOX < 0) continue;   /* behind the camera */
            ff7_wh_cells(t, &q, FF7_WH_PAD_BOX, &i0, &i1);     /* beside it: all of them */
            for (int i = i0; i <= i1; i++)
                if (!(at > hides[i])) for (int j = 0; j < FF7_WH_ROWS; j++) t->w[i][j] = -FF7_WH_BIG;
        }
    t->on = 1;
    return FF7_WH_MADE;
}

/* How high over the lowest ground a thing may be, in a cell and at a distance (in rows of the table) or further, and still be
 * hidden: never more than W (step 5). */
static inline float ff7_wh_height(const float w[FF7_WH_ROWS], float at)
{
    const int j = at < FF7_WH_ROWS - 1 ? (int)at : FF7_WH_ROWS - 1;
    if (j < 1 || w[j] >= FF7_WH_BIG || w[j - 1] <= -FF7_WH_BIG || w[j] < w[j - 1] || j == FF7_WH_ROWS - 1) return w[j];
    return w[j] + (w[j] - w[j - 1]) * (at - j);
}

/* 1: no pixel of the piece can be seen. q: its box placed for this copy (ff7_wc_place), top: its highest vertex, pad: step
 * 7's room for its longest edge (FF7_WH_BIG: not known). */
static inline int ff7_wh_hidden(const ff7_wh_table *t, const ff7_wc_box *q, float top, float pad)
{
    if (!t->on || q->whole) return 0;
    pad += FF7_WH_PAD_BOX;
    float need = top + pad - t->lowest;
    if (!(need < t->tall)) return 0;
    if (need < 1.0f) need = 1.0f;
    const float x = q->c[0], z = q->c[2], far_ = sqrtf(x * x + z * z);
    if (!(far_ + q->h + pad < FF7_WH_ANGLE_MAX * FF7_WC_RADIUS)) return 0;
    const float near_ = ff7_wh_near(q, pad);
    if (!(near_ > FF7_WH_STEP)) return 0;
    int i0, i1;
    if (!ff7_wh_cells(t, q, pad, &i0, &i1) || i0 > i1) return 0;   /* beside the camera; not in the picture: ff7_wc_in_view's to say */
    for (int i = i0; i <= i1; i++) if (!(ff7_wh_height(t->w[i], near_ / FF7_WH_STEP) >= need)) return 0;
    return 1;
}
#endif
