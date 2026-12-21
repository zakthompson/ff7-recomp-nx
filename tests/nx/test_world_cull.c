/* test_world_cull.c - src/host/ff7_world_cull.h (FF7_WORLDMESH_CULL, patches/ffnx/nx-0026: which copies of an external
 * world mesh's shapes the camera and the light can see; S1c Task 19). The reference is FFNx's own shader arithmetic,
 * written out below (misc/FFNx.common.sh ApplySphericalWorld, FFNx.lighting.vert, FFNx.shadowmap.vert): what a test
 * drops must have every sample point of the box outside one and the same clip plane after that arithmetic. */
#include "ff7_world_cull.h"
#include <stdio.h>
#include <stdlib.h>

static int g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

/* ---- the shaders' arithmetic, as they do it (32-bit floats) ---- */

static void shader_bend(const float v[3], float scale, float out[3])
{
    const float rp = -250000.0f * scale;
    const float len = sqrtf(v[0] * v[0] + v[2] * v[2]);
    const float dirx = v[0] / len, dirz = v[2] / len;          /* planedir = normalize(vec2(x, z)) */
    const float zre = v[1] * (1.0f / rp), zim = len * (1.0f / rp);   /* cplx_scale(plane, 1 / rp) */
    const float re = rp * (expf(zre) * cosf(zim)) - rp, im = rp * (expf(zre) * sinf(zim));   /* rp * cplx_exp - (rp, 0) */
    out[0] = im * dirx;
    out[1] = re;
    out[2] = im * dirz;
}
/* row vectors, FFNx's struct matrix: out = p * M */
static void mul_point(const float m[16], const float p[3], float w, float out[4])
{
    for (int c = 0; c < 4; c++) out[c] = p[0] * m[c] + p[1] * m[4 + c] + p[2] * m[8 + c] + w * m[12 + c];
}
static void mul_mat(const float a[16], const float b[16], float out[16])
{
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
    memcpy(out, r, sizeof r);
}

/* The planes a clip position is outside of, as bits (the tests' planes: ff7_world_cull.h's order). */
enum { L = 1, R = 2, B = 4, T = 8, BEHIND = 16, FAR = 32, NEAR = 64 };
static unsigned outside(const float c[4])
{
    return (c[3] + c[0] < 0 ? L : 0) | (c[3] - c[0] < 0 ? R : 0) | (c[3] + c[1] < 0 ? B : 0) | (c[3] - c[1] < 0 ? T : 0) |
           (c[3] < 0 ? BEHIND : 0) | (c[3] - c[2] < 0 ? FAR : 0) | (c[3] + c[2] < 0 ? NEAR : 0);
}

typedef struct { float wv[16], proj[16], vp[16], light[16]; } scene;

/* one box: which planes every sample is outside of (the picture's, and the shadow map's), and whether any is inside */
typedef struct { unsigned view_all, light_all; int view_in, light_in; } samples;
static double rnd(void) { return rand() / (double)RAND_MAX; }
static double span(double a, double b) { return a + (b - a) * rnd(); }

static samples sample(const scene *s, const ff7_wc_bounds *b, float scale, int inner)
{
    samples o = { ~0u, ~0u, 0, 0 };
    float clip[16];
    mul_mat(s->proj, s->vp, clip);
    const int n = 27 + inner;
    for (int i = 0; i < n; i++) {
        float p[3], v[4], bent[3], c[4];
        for (int k = 0; k < 3; k++) {
            const double t = i < 27 ? (i / (k == 0 ? 1 : k == 1 ? 3 : 9) % 3) / 2.0 : rnd();   /* corners, middles, inside */
            p[k] = (float)(b->min[k] + t * (b->max[k] - b->min[k]));
        }
        mul_point(s->wv, p, 1, v);
        shader_bend(v, scale, bent);
        mul_point(clip, bent, 1, c);
        const unsigned ov = outside(c) & ~(unsigned)NEAR;      /* the view test does not use the near plane */
        o.view_all &= ov;
        if (!ov) o.view_in = 1;
        mul_point(s->light, v, 1, c);                          /* FFNx.shadowmap.vert: no bend */
        const unsigned ol = outside(c) & ~(unsigned)BEHIND;
        o.light_all &= ol;
        if (!ol) o.light_in = 1;
    }
    return o;
}

static void identity(float m[16]) { memset(m, 0, 16 * sizeof(float)); m[0] = m[5] = m[10] = m[15] = 1; }

/* A world map camera: `dist` behind the player at (px, py, pz), pitched and turned (degrees), y down as the game's. */
static void make_scene(scene *s, double px, double py, double pz, double pitch, double yaw, double dist, double fovy, double aspect)
{
    const double cy = cos(yaw * M_PI / 180), sy = sin(yaw * M_PI / 180), cp = cos(pitch * M_PI / 180), sp = sin(pitch * M_PI / 180);
    /* rows: where the world's x, y and z axes go in view space (z forward) */
    const double r[3][3] = { { cy, -sy * sp, -sy * cp }, { 0, cp, -sp }, { sy, cy * sp, cy * cp } };
    float *m = s->wv;
    identity(m);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m[4 * i + j] = (float)r[i][j];
    for (int j = 0; j < 3; j++) m[12 + j] = (float)(-(px * r[0][j] + py * r[1][j] + pz * r[2][j]) + (j == 2 ? dist : 0));
    /* a D3D perspective matrix: y down in view space, up in clip space */
    const double f = 1 / tan(fovy * M_PI / 360), zn = 50, zf = 400000;
    memset(s->proj, 0, sizeof s->proj);
    s->proj[0] = (float)(f / aspect);
    s->proj[5] = (float)-f;
    s->proj[10] = (float)(zf / (zf - zn));
    s->proj[11] = 1;
    s->proj[14] = (float)(-zn * zf / (zf - zn));
    identity(s->vp);
    /* the light's box: an orthographic 20,000 each way around the player's view position, turned */
    float rot[16], ortho[16];
    const double a = 0.9, bb = 0.6;
    identity(rot);
    rot[0] = (float)cos(a); rot[2] = (float)-sin(a); rot[8] = (float)sin(a); rot[10] = (float)cos(a);
    float rx[16];
    identity(rx);
    rx[5] = (float)cos(bb); rx[6] = (float)sin(bb); rx[9] = (float)-sin(bb); rx[10] = (float)cos(bb);
    mul_mat(rot, rx, rot);
    float at[4], c[4];
    const float pl[3] = { (float)px, (float)py, (float)pz };
    mul_point(s->wv, pl, 1, at);
    mul_point(rot, at, 0, c);
    for (int j = 0; j < 3; j++) rot[12 + j] = -c[j];
    identity(ortho);
    ortho[0] = ortho[5] = ortho[10] = 1 / 20000.0f;
    mul_mat(rot, ortho, s->light);
}

static ff7_wc_bounds box(double x0, double y0, double z0, double x1, double y1, double z1)
{
    ff7_wc_bounds b;
    ff7_wc_bounds_reset(&b);
    ff7_wc_bounds_add(&b, (float)x0, (float)y0, (float)z0);
    ff7_wc_bounds_add(&b, (float)x1, (float)y1, (float)z1);
    return b;
}
/* a cube of half side h around a point given in view space, for the identity world-view matrix */
static ff7_wc_bounds cube(double x, double y, double z, double h) { return box(x - h, y - h, z - h, x + h, y + h, z + h); }

static int seen(const scene *s, const ff7_wc_bounds *b, float scale)
{
    ff7_wc_view v;
    ff7_wc_box q;
    ff7_wc_view_init(&v, s->proj, s->vp, scale);
    ff7_wc_place(&q, b, s->wv);
    return ff7_wc_in_view(&v, &q);
}
static int lit(const scene *s, const ff7_wc_bounds *b)
{
    ff7_wc_light l;
    ff7_wc_box q;
    ff7_wc_light_init(&l, s->light);
    ff7_wc_place(&q, b, s->wv);
    return ff7_wc_in_light(&l, &q);
}

/* ---- the bounds ---- */
static int test_bounds(void)
{
    ff7_wc_bounds b;
    ff7_wc_bounds_reset(&b);
    CHECK(!b.whole && ff7_wc_bounds_empty(&b));
    ff7_wc_bounds_add(&b, 1, 2, 3);
    CHECK(!ff7_wc_bounds_empty(&b) && b.min[0] == 1 && b.max[2] == 3);
    ff7_wc_bounds_add(&b, -1, 5, 0);
    CHECK(b.min[0] == -1 && b.max[0] == 1 && b.min[1] == 2 && b.max[1] == 5 && b.min[2] == 0 && b.max[2] == 3);
    ff7_wc_bounds c = box(10, 10, 10, 20, 20, 20);
    ff7_wc_bounds_merge(&b, &c);                               /* Task 20: a merged range's bounds */
    CHECK(b.min[0] == -1 && b.max[0] == 20 && b.max[1] == 20 && !b.whole);
    ff7_wc_bounds e;
    ff7_wc_bounds_reset(&e);
    ff7_wc_bounds_merge(&b, &e);                               /* an empty one adds nothing */
    CHECK(b.min[0] == -1 && b.max[0] == 20);
    /* a position that is not a number: the shape's bounds are unknown, it is never dropped */
    ff7_wc_bounds_add(&c, NAN, 0, 0);
    CHECK(c.whole);
    ff7_wc_bounds_merge(&b, &c);
    CHECK(b.whole);
    ff7_wc_bounds i = box(0, 0, 0, 1, 1, 1);
    ff7_wc_bounds_add(&i, INFINITY, 0, 0);
    CHECK(i.whole);
    scene s;
    make_scene(&s, 0, 0, 0, 30, 0, 10000, 60, 16 / 9.0);
    ff7_wc_bounds far_away = box(5e5, 5e5, -5e5, 5e5 + 1, 5e5 + 1, -5e5 + 1);
    CHECK(!seen(&s, &far_away, 1) && !lit(&s, &far_away));
    far_away.whole = 1;
    CHECK(seen(&s, &far_away, 1) && lit(&s, &far_away));
    /* matrices that are not numbers: kept (a comparison with NaN never drops) */
    ff7_wc_bounds ok = cube(0, 0, 1000, 10);
    scene bad = s;
    bad.wv[0] = NAN;
    CHECK(seen(&bad, &ok, 1) && lit(&bad, &ok));
    bad = s;
    bad.proj[0] = NAN; bad.proj[5] = NAN; bad.proj[10] = NAN; bad.proj[11] = NAN; bad.light[0] = NAN; bad.light[1] = NAN;
    bad.light[2] = NAN;
    CHECK(seen(&bad, &far_away, 1) && lit(&bad, &ok));
    return 0;
}

/* the header's bend is the shader's */
static int test_bend(void)
{
    for (int i = 0; i < 20000; i++) {
        const float v[3] = { (float)span(-4e5, 4e5), (float)span(-1e5, 1e5), (float)span(-4e5, 4e5) };
        const float scale = i % 3 == 0 ? 1.0f : i % 3 == 1 ? 1.5f : 4.0f;
        float a[3], b[3];
        shader_bend(v, scale, a);
        ff7_wc_bend_at at;
        ff7_wc_bend(v, 250000.0f * scale, &at);
        memcpy(b, at.p, sizeof b);
        for (int k = 0; k < 3; k++) CHECK(fabsf(a[k] - b[k]) < 1.0f * scale);
        /* its derivative along a step of 100 units: the difference quotient, to the second-order term */
        const float d[3] = { (float)span(-58, 58), (float)span(-58, 58), (float)span(-58, 58) };
        const float w[3] = { v[0] + d[0], v[1] + d[1], v[2] + d[2] };
        float j[3];
        ff7_wc_bend_step(&at, d, j);
        double p0[3], p1[3];
        for (int e = 0; e < 2; e++) {   /* the same formula in 64 bits: the differences are small */
            const float *q = e ? w : v;
            const double rp = -250000.0 * scale, r = sqrt((double)q[0] * q[0] + (double)q[2] * q[2]), x = exp(q[1] / rp);
            double *o = e ? p1 : p0;
            o[0] = rp * x * sin(r / rp) * q[0] / r; o[1] = rp * x * cos(r / rp) - rp; o[2] = rp * x * sin(r / rp) * q[2] / r;
        }
        for (int k = 0; k < 3; k++) CHECK(fabs(p1[k] - p0[k] - j[k]) < 0.1);
    }
    /* straight ahead of the camera's axis (x = z = 0), where the shader divides by 0: finite here */
    ff7_wc_bend_at at;
    const float up[3] = { 0, 1000, 0 }, d[3] = { 1, 0, 0 };
    float j[3];
    ff7_wc_bend(up, 250000.0f, &at);
    ff7_wc_bend_step(&at, d, j);
    CHECK(isfinite(at.p[0]) && fabsf(at.p[0]) < 1 && fabsf(at.p[1] - 998.0f) < 1 && fabsf(j[0] - 1.0f) < 0.01f);
    return 0;
}

/* The two bounds of the header, on their own, in 64 bits: for steps d of any length and direction from any point v, with
 * s0 the largest exp(-y / R) within |d|, the bend moves v by at most s0 |d|, and differs from its linear image by at
 * most 1.03 s0 |d|^2 / R. The largest ratios seen are printed: the first bound is reached, the second is about twice
 * what is needed (the terms its proof adds up partly cancel). */
static void bend64(const double v[3], double radius, double o[3])
{
    const double r = sqrt(v[0] * v[0] + v[2] * v[2]), s = exp(-v[1] / radius), a = r / radius;
    const double k = r > 0 ? radius * s * sin(a) / r : s;
    o[0] = k * v[0]; o[1] = radius - radius * s * cos(a); o[2] = k * v[2];
}
static int test_bend_bounds(void)
{
    const double R = 250000;
    double most1 = 0, most2 = 0;
    for (int i = 0; i < 1000000; i++) {
        const double far_ = i % 4 ? 4e5 : 1.6e6;               /* past half way round the sphere too */
        const double v[3] = { span(-far_, far_), span(-2e5, 2e5), span(-far_, far_) };
        double u[3] = { span(-1, 1), span(-1, 1), span(-1, 1) };
        const double n = sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), h = pow(10, span(2, 5.5));
        if (n < 0.01) continue;
        double w[3], a[3], b[3], j[3] = { 0, 0, 0 };
        for (int k = 0; k < 3; k++) { u[k] *= h / n; w[k] = v[k] + u[k]; }
        bend64(v, R, a);
        bend64(w, R, b);
        const double eps = 1.0;                                /* the derivative, from a central difference */
        double p[3], m[3], bp[3], bm[3];
        for (int k = 0; k < 3; k++) { p[k] = v[k] + u[k] / h * eps; m[k] = v[k] - u[k] / h * eps; }
        bend64(p, R, bp);
        bend64(m, R, bm);
        for (int k = 0; k < 3; k++) j[k] = (bp[k] - bm[k]) / (2 * eps) * h;
        double d1 = 0, d2 = 0;
        for (int k = 0; k < 3; k++) { d1 += (b[k] - a[k]) * (b[k] - a[k]); d2 += (b[k] - a[k] - j[k]) * (b[k] - a[k] - j[k]); }
        const double s0 = exp(-(v[1] - h) / R), r1 = sqrt(d1) / (s0 * h), r2 = (sqrt(d2) - 1e-3) / (1.03 * s0 * h * h / R);
        if (r1 > most1) most1 = r1;
        if (r2 > most2) most2 = r2;
        CHECK(r1 <= 1 && r2 <= 1);
    }
    printf("  bend: moved at most %.3f of bound 1, off its linear image at most %.3f of bound 2\n", most1, most2);
    CHECK(most1 > 0.95 && most2 > 0.4);
    return 0;
}

/* ---- the view test ---- */
static int test_view_cases(void)
{
    scene s;
    make_scene(&s, 0, 0, 0, 0, 0, 0, 60, 1);                   /* the camera at the origin: view space is world space */
    ff7_wc_bounds b = cube(0, 0, 20000, 1000);
    CHECK(seen(&s, &b, 1));                                    /* inside */
    /* outside each side, far from the edge (60 degrees: 0.577 * z each way) */
    const double z = 40000, e = z * tan(30 * M_PI / 180);
    b = cube(-e - 6000, 0, z, 1000); CHECK(!seen(&s, &b, 1));
    b = cube(e + 6000, 0, z, 1000); CHECK(!seen(&s, &b, 1));
    b = cube(0, -e - 9000, z, 1000); CHECK(!seen(&s, &b, 1));  /* up: the bend brings it 3,200 down */
    b = cube(0, e + 6000, z, 1000); CHECK(!seen(&s, &b, 1));
    b = cube(0, 0, -20000, 1000); CHECK(!seen(&s, &b, 1));     /* behind */
    b = cube(0, 0, 700000, 1000); CHECK(!seen(&s, &b, 1));     /* bent to the far side: under the picture */
    /* touching each side: a corner just inside the edge */
    for (int side = 0; side < 4; side++) {
        const double out = e + 1700;   /* the cube's near corner is inside by some hundreds of units */
        b = cube(side == 0 ? -out : side == 1 ? out : 0, side == 2 ? -out : side == 3 ? out - 3000 : 0, z, 2500);
        CHECK(sample(&s, &b, 1, 4000).view_in);
        CHECK(seen(&s, &b, 1));
    }
    b = cube(0, 0, -900, 1000); CHECK(seen(&s, &b, 1));        /* touching the camera's own plane */
    /* a huge shape all around the camera, and one whose box is flat and wide under it */
    b = box(-3e5, -3e5, -3e5, 3e5, 3e5, 3e5); CHECK(seen(&s, &b, 1));
    b = box(-3e5, 3000, -3e5, 3e5, 3000, 3e5); CHECK(seen(&s, &b, 1));
    return 0;
}

/* Shapes the bend moves across an edge: judged where the shader puts them, not where they are. */
static int test_view_bent(void)
{
    scene s;
    make_scene(&s, 0, 0, 0, 0, 0, 0, 60, 1);
    /* 200,000 ahead and 130,000 up: above the picture (0.65 of z) unbent, bent into it */
    ff7_wc_bounds b = cube(0, -130000, 200000, 2000);
    float c[4], p[3] = { 0, -130000, 200000 };
    mul_point(s.proj, p, 1, c);
    CHECK(outside(c) != 0);
    CHECK(sample(&s, &b, 1, 100).view_in && seen(&s, &b, 1));
    /* 200,000 ahead and 100,000 down: in the picture unbent, bent out under it */
    b = cube(0, 100000, 200000, 2000);
    p[1] = 100000;
    mul_point(s.proj, p, 1, c);
    CHECK(outside(c) == 0);
    CHECK(!sample(&s, &b, 1, 100).view_in && !seen(&s, &b, 1));
    /* behind the camera, more than half way round the sphere (over pi * 250,000 away): bent in front of it. High
     * enough to be over its far side, it is in the picture */
    p[1] = 0; p[2] = -1200000;
    float bent[3];
    shader_bend(p, 1, bent);
    CHECK(bent[2] > 200000);                                   /* the bend really brings it in front */
    b = cube(0, 0, -1200000, 2000);
    CHECK(sample(&s, &b, 1, 100).view_in == seen(&s, &b, 1) || seen(&s, &b, 1));
    int in = 0;
    for (double y = -400000; y <= 400000; y += 10000) {
        b = cube(0, y, -1200000, 2000);
        const samples o = sample(&s, &b, 1, 100);
        in += o.view_in;
        CHECK(!o.view_in || seen(&s, &b, 1));
    }
    CHECK(in > 0);
    return 0;
}

/* What is dropped is outside one plane at every sample, for random cameras and boxes of every size; and the test does
 * drop: of the boxes with every sample outside one plane by a clear distance, nearly all. */
static int test_view_random(void)
{
    long dropped = 0, could = 0, kept_in = 0;
    for (int i = 0; i < 60000; i++) {
        scene s;
        const double px = span(0, 294912), pz = span(0, 229376);
        make_scene(&s, px, span(-3000, 500), pz, span(-5, 89), span(0, 360), span(2000, 35000), span(30, 75), i % 2 ? 16 / 9.0 : 4 / 3.0);
        const float scale = i % 10 ? 1.0f : 1.5f;
        const double size = pow(10, span(1, 5.3));
        const double away = pow(10, span(3, 5.5)), dir = span(0, 2 * M_PI);      /* near and far alike */
        const double x = px + away * cos(dir), y = span(-12000, 2000), z = pz + away * sin(dir);
        const ff7_wc_bounds b = box(x, y, z, x + size * rnd(), y + (size < 8000 ? size : 8000) * rnd(), z + size * rnd());
        const samples o = sample(&s, &b, scale, 40);
        const int keep = seen(&s, &b, scale);
        if (o.view_in) kept_in++;
        CHECK(!o.view_in || keep);                             /* never drops what is seen ... */
        CHECK(keep || o.view_all);                             /* ... and only what one plane has all of outside */
        dropped += !keep;
        could += o.view_all != 0;
    }
    printf("  view: %ld of 60000 random boxes dropped, %ld had every sample outside one plane, %ld had one inside\n", dropped,
           could, kept_in);
    CHECK(kept_in > 5000 && dropped > 25000 && dropped > could * 93 / 100);
    return 0;
}

/* The numerical margin: a GPU's sin and cos may be off by 2^-11 (Vulkan's bound), which moves the bent point by up to 122
 * units (250,000 / 2^11) times exp(-y / R) up or down and along its heading: a point whose bend is that close to the
 * top or the bottom edge is kept. The heading itself has no sine in it: a point 40 units inside a side edge, unbent,
 * is kept. (Up to 160,000 ahead: further, this camera's far plane and bottom edge cut in.) */
static int test_view_margin(void)
{
    scene s;
    make_scene(&s, 0, 0, 0, 0, 0, 0, 60, 1);
    for (double z = 5000; z < 160000; z += 5000) {
        for (int bottom = 0; bottom < 2; bottom++) {
            double in = 0, out = bottom ? 4 * z : -4 * z;
            for (int k = 0; k < 60; k++) {
                const double mid = (in + out) / 2;
                float p[3] = { 0, (float)mid, (float)z }, q[3], c[4];
                shader_bend(p, 1, q);
                const float err = 122 * expf((float)-mid / 250000);
                q[1] += bottom ? -err : err;
                q[2] += err;
                mul_point(s.proj, q, 1, c);
                if (outside(c) & (bottom ? B : T)) out = mid; else in = mid;
            }
            const ff7_wc_bounds b = box(0, in, z, 0, in, z);
            CHECK(seen(&s, &b, 1));
        }
        const double e = z * tan(30 * M_PI / 180) - 40;
        ff7_wc_bounds b = box(e, 0, z, e, 0, z);
        CHECK(seen(&s, &b, 1));
        b = box(-e, 0, z, -e, 0, z);
        CHECK(seen(&s, &b, 1));
    }
    return 0;
}

/* ---- the shadow map's box ---- */
static int test_light(void)
{
    scene s;
    make_scene(&s, 100000, 0, 90000, 35, 40, 10000, 60, 16 / 9.0);
    ff7_wc_bounds b = cube(100000, 0, 90000, 500);
    CHECK(lit(&s, &b));                                        /* the player */
    b = cube(160000, 0, 90000, 2000); CHECK(!lit(&s, &b));
    b = cube(100000, 0, 30000, 2000); CHECK(!lit(&s, &b));
    b = box(0, -5000, 0, 294912, 500, 229376); CHECK(lit(&s, &b));   /* the whole world around it */
    b = box(100000, -90000, 90000, 100000, 90000, 90000); CHECK(lit(&s, &b));   /* a line through it, its ends outside */
    /* each side, from both sides: a view with no rotation, the box +-20,000 around the origin */
    scene o;
    identity(o.wv); identity(o.light); identity(o.proj); identity(o.vp);
    o.light[0] = o.light[5] = o.light[10] = 1 / 20000.0f;
    for (int axis = 0; axis < 3; axis++)
        for (int sign = -1; sign <= 1; sign += 2) {
            double c[3] = { 0, 0, 0 };
            c[axis] = sign * 21000.0;
            b = cube(c[0], c[1], c[2], 1001); CHECK(lit(&o, &b));   /* touching */
            b = cube(c[0], c[1], c[2], 1000); CHECK(lit(&o, &b));   /* exactly on the edge: kept */
            c[axis] = sign * 21500.0;
            b = cube(c[0], c[1], c[2], 1000); CHECK(!lit(&o, &b));  /* 500 units outside */
        }
    long dropped = 0, in = 0, could = 0;
    for (int i = 0; i < 60000; i++) {
        const double px = span(0, 294912), pz = span(0, 229376);
        make_scene(&s, px, span(-3000, 500), pz, span(-5, 89), span(0, 360), span(2000, 35000), 60, 1);
        const double size = pow(10, span(1, 5)), x = px + span(-6e4, 6e4), y = span(-12000, 2000), z = pz + span(-6e4, 6e4);
        b = box(x, y, z, x + size * rnd(), y + (size < 8000 ? size : 8000) * rnd(), z + size * rnd());
        const samples q = sample(&s, &b, 1, 40);
        const int keep = lit(&s, &b);
        CHECK(!q.light_in || keep);
        CHECK(keep || q.light_all);
        dropped += !keep; in += q.light_in; could += q.light_all != 0;
    }
    printf("  light: %ld of 60000 random boxes dropped, %ld had every sample outside one plane, %ld had one inside\n", dropped, could, in);
    CHECK(in > 5000 && dropped > 20000 && dropped > could * 95 / 100);
    return 0;
}

/* The nine copies of the world: one box placed once, then moved to each copy's matrix, is the box shifted by the grid's
 * 294,912 x 229,376 (and the mesh's 500 up) in world space. */
static int test_grid(void)
{
    scene s;
    make_scene(&s, 30000, 0, 200000, 40, 210, 12000, 50, 16 / 9.0);
    const ff7_wc_bounds b = box(20000, -4000, 190000, 42000, 500, 222000);
    ff7_wc_view v;
    ff7_wc_view_init(&v, s.proj, s.vp, 1);
    ff7_wc_light l;
    ff7_wc_light_init(&l, s.light);
    ff7_wc_box q;
    int kept = 0, moved = 0;
    for (int gx = -1; gx <= 1; gx++)
        for (int gz = -1; gz <= 1; gz++) {
            float g[16], wv[16];
            identity(g);
            g[12] = gx * 294912.0f; g[13] = -500; g[14] = gz * 229376.0f;
            mul_mat(g, s.wv, wv);
            if (!moved++) ff7_wc_place(&q, &b, wv);
            else ff7_wc_move(&q, &b, wv);
            const ff7_wc_bounds shifted = box(20000 + gx * 294912.0, -4500, 190000 + gz * 229376.0, 42000 + gx * 294912.0, 0,
                                              222000 + gz * 229376.0);
            CHECK(ff7_wc_in_view(&v, &q) == seen(&s, &shifted, 1) && ff7_wc_in_light(&l, &q) == lit(&s, &shifted));
            scene t = s;
            memcpy(t.wv, wv, sizeof wv);
            CHECK(!sample(&t, &b, 1, 200).view_in || ff7_wc_in_view(&v, &q));
            kept += ff7_wc_in_view(&v, &q);
        }
    CHECK(kept >= 1 && kept < 9);
    return 0;
}

static int test_knob(void)
{
    int bad;
    CHECK(ff7_wc_knob(NULL, &bad) == 1 && !bad);
    CHECK(ff7_wc_knob("", &bad) == 1 && !bad);
    CHECK(ff7_wc_knob("1", &bad) == 1 && !bad);
    CHECK(ff7_wc_knob("0", &bad) == 0 && !bad);
    CHECK(ff7_wc_knob("off", &bad) == 1 && bad);
    CHECK(ff7_wc_knob("01", &bad) == 1 && bad);
    return 0;
}

int main(void)
{
    srand(20);
    if (test_bounds() || test_bend() || test_bend_bounds() || test_view_cases() || test_view_bent() || test_view_random() || test_view_margin() ||
        test_light() || test_grid() || test_knob())
        return 1;
    printf("test_world_cull: ok (%d checks)\n", g_checks);
    return 0;
}
