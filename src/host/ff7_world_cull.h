/*
 * ff7_world_cull.h - which copies of an external world mesh's shapes the camera and the light can see
 * (FF7_WORLDMESH_CULL; S1c Task 19). Pure arithmetic on bounds, header only; the drawing is FFNx's
 * (patches/ffnx/nx-0026: ff7/world/renderer.cpp drawWorldMapExternalMesh). Tests: tests/nx/test_world_cull.c.
 *
 * FFNx draws every shape of the mesh nine times (the world repeats every 294,912 x 229,376 units), dropping only copies
 * over 275,000 units away, behind the camera, or over 175,000 to a side: more than a whole world is left, and each
 * copy left is drawn twice with Advanced lighting on. Two tests here, on a bounding box in the shape's vertex space:
 *
 * The picture (ff7_wc_in_view). FFNx's vertex shaders bend the world before they project it (misc/FFNx.common.sh
 * ApplySphericalWorld, in FFNx.vert and FFNx.lighting.vert), so the box is judged where it is bent to. With R =
 * 250,000 x the shader's rate, a view-space point (x, y, z), q = (x, z), a = |q| / R and s = exp(-y / R), the shader's
 * result is
 *     bend(p) = R (0, 1, 0) + R s ( sin(a) q/|q| , -cos(a) )        [the q part in x and z, the other in y]
 * a sphere's exponential map times s. Two bounds follow for a box with centre c and half diagonal h, s0 the largest s
 * in it (s at y = c.y - h):
 *   1. the map stretches no direction by more than s (along q by exactly s, across it by s sin(a)/a, along y by s), so
 *      the bent box lies within s0 h of bend(c);
 *   2. its second derivative along a unit direction (u_q, u_y) is at most (s / R) (u_y^2 + 2 |u_y| |u_q| + 1.1 |u_q|^2)
 *      <= 2.06 s / R (the sphere map's own second derivative is 1 along q and across it, and its mixed one is at most
 *      0.44, which make 1.1), so the bent box lies within 1.03 s0 h^2 / R of the plane-by-plane linear image of the
 *      box: bend(c) + bend'(c) (p - c).
 * For each clip plane the smaller of the two is the furthest the bent box can reach towards the inside. A copy is
 * dropped only when that is still outside the plane by FF7_WC_MARGIN of R (times s0 when that is over 1), room for a GPU's exp, sin and cos (Vulkan
 * allows sin and cos an error of 2^-11; FF7_WC_MARGIN is four times that). A third bound is exact:
 *   3. the bend keeps the heading q/|q|, and its reach along it, R s sin(a), is positive while a < pi (less than half
 *      way round the sphere). So a plane that holds the camera's vertical axis (n.y = 0 and d = 0: the picture's left and
 *      right sides and the camera's own plane) has a bent point outside exactly when it has the unbent one outside. A
 *      GPU's error in the sine changes the reach along the heading only, not the side.
 * The triangles are flat between bent vertices, so when all vertices are outside one plane nothing of them is drawn.
 * Planes: the four sides, the camera's own plane (w = 0) and the far plane; the near plane is left out (its place
 * depends on the graphics API).
 *
 * The shadow map (ff7_wc_in_light). FFNx.shadowmap.vert does NOT bend the world (nor does the lit shader when it looks
 * the shadow up: v_shadow0 comes from the unbent position), and the light's projection is orthographic: the box is
 * tested exactly, against the six sides of the light's box, with 1% to spare. What is dropped would have been clipped.
 *
 * Anything that is not a number keeps the copy: a comparison with NaN is never "outside".
 *
 * Matrices are FFNx's struct matrix: row vectors, p' = p M, sixteen floats row by row.
 */
#ifndef FF7_WORLD_CULL_H
#define FF7_WORLD_CULL_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#define FF7_WC_RADIUS 250000.0f        /* the shader's radius at rate 1 */
#define FF7_WC_MARGIN (4.0f / 2048.0f) /* of the radius: 488 units at rate 1 */
#define FF7_WC_AXIS_MARGIN 16.0f       /* units, bound 3: room for the rounding of positions up to 1,000,000 */
#define FF7_WC_LIGHT_MARGIN 0.01f      /* of the light's box, half its side being 1 */

/* ---- bounds (vertex space) ---- */
typedef struct {
    float min[3], max[3];
    int whole;                         /* not known (a position that is not a number): never dropped */
} ff7_wc_bounds;

static inline void ff7_wc_bounds_reset(ff7_wc_bounds *b)
{
    for (int k = 0; k < 3; k++) { b->min[k] = INFINITY; b->max[k] = -INFINITY; }
    b->whole = 0;
}
static inline int ff7_wc_bounds_empty(const ff7_wc_bounds *b) { return !b->whole && b->min[0] > b->max[0]; }
static inline void ff7_wc_bounds_add(ff7_wc_bounds *b, float x, float y, float z)
{
    const float p[3] = { x, y, z };
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) { b->whole = 1; return; }
    for (int k = 0; k < 3; k++) {
        if (p[k] < b->min[k]) b->min[k] = p[k];
        if (p[k] > b->max[k]) b->max[k] = p[k];
    }
}
/* Several shapes drawn as one range: the box around their boxes. */
static inline void ff7_wc_bounds_merge(ff7_wc_bounds *b, const ff7_wc_bounds *o)
{
    if (o->whole) b->whole = 1;
    if (ff7_wc_bounds_empty(o)) return;
    for (int k = 0; k < 3; k++) {
        if (o->min[k] < b->min[k]) b->min[k] = o->min[k];
        if (o->max[k] > b->max[k]) b->max[k] = o->max[k];
    }
}

/* ---- a box in view space ---- */
typedef struct {
    float c[3];                        /* its centre */
    float a[3][3];                     /* its three half edges */
    float h;                           /* no point of it is further from the centre */
    int whole;
} ff7_wc_box;

static inline float ff7_wc_dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* The placed box moved to another copy of the world: `world_view` differs from ff7_wc_place's in its translation only. */
static inline void ff7_wc_move(ff7_wc_box *q, const ff7_wc_bounds *b, const float world_view[16])
{
    const float x = 0.5f * (b->min[0] + b->max[0]), y = 0.5f * (b->min[1] + b->max[1]), z = 0.5f * (b->min[2] + b->max[2]);
    for (int j = 0; j < 3; j++) q->c[j] = x * world_view[j] + y * world_view[4 + j] + z * world_view[8 + j] + world_view[12 + j];
}
static inline void ff7_wc_place(ff7_wc_box *q, const ff7_wc_bounds *b, const float world_view[16])
{
    q->whole = b->whole || ff7_wc_bounds_empty(b);
    for (int i = 0; i < 3; i++) {
        const float half = 0.5f * (b->max[i] - b->min[i]);
        for (int j = 0; j < 3; j++) q->a[i][j] = half * world_view[4 * i + j];
    }
    /* the longest half diagonal, whatever the matrix's angles */
    const float d = ff7_wc_dot(q->a[0], q->a[0]) + ff7_wc_dot(q->a[1], q->a[1]) + ff7_wc_dot(q->a[2], q->a[2]) +
                    2.0f * (fabsf(ff7_wc_dot(q->a[0], q->a[1])) + fabsf(ff7_wc_dot(q->a[0], q->a[2])) + fabsf(ff7_wc_dot(q->a[1], q->a[2])));
    q->h = sqrtf(d);
    ff7_wc_move(q, b, world_view);
}

/* ---- the bend ---- */
typedef struct {
    float p[3];                        /* bend(v) */
    float dir[2];                      /* q/|q|: x, z */
    float s, sin_a, cos_a, sinc_a;     /* sinc_a: sin(a) / a */
} ff7_wc_bend_at;

static inline void ff7_wc_bend(const float v[3], float radius, ff7_wc_bend_at *o)
{
    const float r = sqrtf(v[0] * v[0] + v[2] * v[2]), a = r / radius;
    o->dir[0] = r > 0 ? v[0] / r : 1.0f;
    o->dir[1] = r > 0 ? v[2] / r : 0.0f;
    if (r != r) o->dir[0] = o->dir[1] = r;   /* not a number stays one */
    o->s = expf(-v[1] / radius);
    o->sin_a = sinf(a);
    o->cos_a = cosf(a);
    o->sinc_a = a > 1e-4f ? o->sin_a / a : 1.0f;
    const float m = radius * o->s * o->sin_a;
    o->p[0] = m * o->dir[0];
    o->p[1] = radius - radius * o->s * o->cos_a;
    o->p[2] = m * o->dir[1];
}
/* bend'(v) d: where the bend moves a small step d. */
static inline void ff7_wc_bend_step(const ff7_wc_bend_at *o, const float d[3], float out[3])
{
    const float along = d[0] * o->dir[0] + d[2] * o->dir[1];
    const float m = o->s * (along * (o->cos_a - o->sinc_a) - d[1] * o->sin_a);
    out[0] = m * o->dir[0] + o->s * o->sinc_a * d[0];
    out[1] = o->s * (along * o->sin_a + d[1] * o->cos_a);
    out[2] = m * o->dir[1] + o->s * o->sinc_a * d[2];
}

/* ---- the picture ---- */
typedef struct {
    float n[3], d, len;                /* inside: n.p + d >= 0; len = |n| */
    int axis;                          /* it holds the y axis: n[1] and d are 0 (bound 3) */
} ff7_wc_plane;
enum { FF7_WC_VIEW_PLANES = 6 };                       /* left, right, bottom, top, the camera's own plane, far */
typedef struct {
    ff7_wc_plane p[FF7_WC_VIEW_PLANES];
    float radius;                      /* 0: no bend */
} ff7_wc_view;

/* The clip plane sign * column c + w of the row-vector matrix m (c < 0: w alone). */
static inline void ff7_wc_plane_of(ff7_wc_plane *o, const float m[16], int c, float sign)
{
    for (int i = 0; i < 3; i++) o->n[i] = m[4 * i + 3] + (c < 0 ? 0.0f : sign * m[4 * i + c]);
    o->d = m[15] + (c < 0 ? 0.0f : sign * m[12 + c]);
    o->len = sqrtf(ff7_wc_dot(o->n, o->n));
    o->axis = o->n[1] == 0.0f && o->d == 0.0f;
}
/* projection, viewport: the shader's d3dProjection and d3dViewport uniforms; rate: its sphericalWorldRate (0: it does
 * not bend). */
static inline void ff7_wc_view_init(ff7_wc_view *v, const float projection[16], const float viewport[16], float rate)
{
    float m[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            m[4 * i + j] = 0;
            for (int k = 0; k < 4; k++) m[4 * i + j] += projection[4 * i + k] * viewport[4 * k + j];
        }
    ff7_wc_plane_of(&v->p[0], m, 0, 1);
    ff7_wc_plane_of(&v->p[1], m, 0, -1);
    ff7_wc_plane_of(&v->p[2], m, 1, 1);
    ff7_wc_plane_of(&v->p[3], m, 1, -1);
    ff7_wc_plane_of(&v->p[4], m, -1, 0);
    ff7_wc_plane_of(&v->p[5], m, 2, -1);
    v->radius = rate > 0 ? FF7_WC_RADIUS * rate : 0;
}
/* The furthest any point of the unbent box reaches towards the plane's inside. */
static inline float ff7_wc_reach(const ff7_wc_plane *p, const ff7_wc_box *q)
{
    return ff7_wc_dot(p->n, q->c) + p->d + fabsf(ff7_wc_dot(p->n, q->a[0])) + fabsf(ff7_wc_dot(p->n, q->a[1])) +
           fabsf(ff7_wc_dot(p->n, q->a[2]));
}
/* 0: no point of the box, bent as the shader bends it, is in the picture. 1: some may be. */
static inline int ff7_wc_in_view(const ff7_wc_view *v, const ff7_wc_box *q)
{
    if (q->whole) return 1;
    if (v->radius > 0 && sqrtf(q->c[0] * q->c[0] + q->c[2] * q->c[2]) + q->h < 3.0f * v->radius)   /* bound 3: before any sine */
        for (int i = 0; i < FF7_WC_VIEW_PLANES; i++)
            if (v->p[i].axis && ff7_wc_reach(&v->p[i], q) + FF7_WC_AXIS_MARGIN * v->p[i].len < 0) return 0;
    ff7_wc_bend_at at;
    float reach, curve, margin, e[3][3];
    int steps = 0;
    if (v->radius > 0) {
        ff7_wc_bend(q->c, v->radius, &at);
        const float s0 = at.s * expf(q->h / v->radius);
        reach = s0 * q->h;
        curve = 1.03f * reach * q->h / v->radius;
        margin = FF7_WC_MARGIN * v->radius * (s0 > 1 ? s0 : 1);   /* the sines are scaled by s in the shader */
    } else {
        memcpy(at.p, q->c, sizeof at.p);
        memcpy(e, q->a, sizeof e);
        steps = 1;
        reach = q->h;
        curve = 0;
        margin = FF7_WC_MARGIN * FF7_WC_RADIUS;
    }
    for (int i = 0; i < FF7_WC_VIEW_PLANES; i++) {
        const ff7_wc_plane *p = &v->p[i];
        const float f = ff7_wc_dot(p->n, at.p) + p->d + p->len * margin;
        if (!(f < 0)) continue;                          /* the centre is inside this plane, or on its margin */
        if (f + p->len * reach < 0) return 0;            /* bound 1 */
        if (!steps) {
            for (int k = 0; k < 3; k++) ff7_wc_bend_step(&at, q->a[k], e[k]);
            steps = 1;
        }
        if (f + fabsf(ff7_wc_dot(p->n, e[0])) + fabsf(ff7_wc_dot(p->n, e[1])) + fabsf(ff7_wc_dot(p->n, e[2])) + p->len * curve < 0)
            return 0;                                    /* bound 2 */
    }
    return 1;
}

/* ---- the light's box ---- */
typedef struct { ff7_wc_plane p[6]; } ff7_wc_light;
/* light_view_proj: the shader's lightViewProjMatrix, from view space (orthographic). */
static inline void ff7_wc_light_init(ff7_wc_light *l, const float light_view_proj[16])
{
    for (int i = 0; i < 6; i++) ff7_wc_plane_of(&l->p[i], light_view_proj, i / 2, i % 2 ? -1.0f : 1.0f);
}
/* 0: the shadow map's box clips every point of the box (depth from -1, which holds a 0..1 range too). */
static inline int ff7_wc_in_light(const ff7_wc_light *l, const ff7_wc_box *q)
{
    if (q->whole) return 1;
    for (int i = 0; i < 6; i++) {
        const ff7_wc_plane *p = &l->p[i];
        if (ff7_wc_reach(p, q) + FF7_WC_LIGHT_MARGIN < 0) return 0;
    }
    return 1;
}

/* FF7_WORLDMESH_CULL's text: unset, empty or "1": on; "0": off; anything else: on, *bad set. */
static inline int ff7_wc_knob(const char *e, int *bad)
{
    *bad = e && *e && strcmp(e, "0") && strcmp(e, "1");
    return !(e && !strcmp(e, "0"));
}
#endif
