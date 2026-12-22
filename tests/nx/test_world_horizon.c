/* src/host/ff7_world_horizon.h: which pieces of an external world mesh are behind the world's bend (FF7_WORLDMESH_HORIZON).
 * The oracle here is written on its own, in double: a point is bent as FFNx's vertex shaders bend it (and moved by as much as a
 * GPU's sine may be off), the straight sight line to it is followed back through the bend, and somewhere on the way it must be
 * under the lowest ground, at a place where FFNx certainly draws the ground. One piece dropped without that fails the test. */
#include "ff7_world_horizon.h"
#include <stdio.h>
#include <stdlib.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
static double rnd(void) { return rand() / (double)RAND_MAX; }
static double span(double a, double b) { return a + (b - a) * rnd(); }
static const double R = 250000.0, SLIP = 1.0 / 2048.0;   /* the radius; Vulkan's allowance for sin and cos */

/* FFNx.common.sh ApplySphericalWorld at rate 1; es, ec: how far off the sine and the cosine are */
static void bend(const double v[3], double es, double ec, double o[3])
{
    const double rp = -R, len = sqrt(v[0] * v[0] + v[2] * v[2]), e = exp(v[1] / rp);
    const double re = rp * (e * (cos(len / rp) + ec)) - rp, im = rp * (e * (sin(len / rp) + es));
    o[0] = im * v[0] / len;
    o[1] = re;
    o[2] = im * v[2] / len;
}
static void unbend(const double o[3], double v[3])
{
    const double m = sqrt(o[0] * o[0] + o[2] * o[2]), up = R - o[1], a = atan2(m, up);
    v[0] = m > 0 ? o[0] / m * a * R : 0;
    v[2] = m > 0 ? o[2] / m * a * R : 0;
    v[1] = -R * log(sqrt(m * m + up * up) / R);
}

/* ---- a camera ---- */
typedef struct {
    float wv[16], player[2];
    double eye[3];
    ff7_wc_view view;
    ff7_wh_ground ground;
} scene;
static const float IDENTITY[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

/* The game's: right x, down y, ahead z. Heights are the vertices' own (what the draw takes off is in the matrix). */
static void look(scene *s, double x, double y, double z, double yaw, double pitch, double roll, double wide)
{
    const double F[3] = { sin(yaw) * cos(pitch), -sin(pitch), cos(yaw) * cos(pitch) }, D0[3] = { -sin(yaw) * sin(pitch), -cos(pitch), -cos(yaw) * sin(pitch) };
    const double R0[3] = { D0[1] * F[2] - D0[2] * F[1], D0[2] * F[0] - D0[0] * F[2], D0[0] * F[1] - D0[1] * F[0] };
    memset(s->wv, 0, sizeof s->wv);
    s->wv[15] = 1;
    for (int k = 0; k < 3; k++) {
        s->wv[4 * k] = (float)(cos(roll) * R0[k] + sin(roll) * D0[k]);
        s->wv[4 * k + 1] = (float)(cos(roll) * D0[k] - sin(roll) * R0[k]);
        s->wv[4 * k + 2] = (float)F[k];
    }
    s->eye[0] = x; s->eye[1] = y; s->eye[2] = z;
    for (int j = 0; j < 3; j++) s->wv[12 + j] = -(float)(x * s->wv[j] + y * s->wv[4 + j] + z * s->wv[8 + j]);
    const float p[16] = { (float)(.302959 / wide), 0, 0, 0, 0, -1, 0, 0, 0, 0, .29693f, .302959f, 0, 0, -151.89873f, 0 };
    ff7_wc_view_init(&s->view, p, IDENTITY, 1.0f);
}
static void copy_matrix(const scene *s, double dx, double dz, float o[16])
{
    memcpy(o, s->wv, sizeof s->wv);
    for (int j = 0; j < 3; j++) o[12 + j] += (float)(dx * s->wv[j] + dz * s->wv[8 + j]);
}
static void to_view(const float m[16], const double p[3], double v[3])
{
    for (int j = 0; j < 3; j++) v[j] = p[0] * m[j] + p[1] * m[4 + j] + p[2] * m[8 + j] + m[12 + j];
}
static void to_world(const scene *s, const double v[3], double w[3])
{
    for (int i = 0; i < 3; i++) w[i] = s->eye[i] + v[0] * s->wv[4 * i] + v[1] * s->wv[4 * i + 1] + v[2] * s->wv[4 * i + 2];
}

/* The place, undone, at the part u of the sight line to the bent point b: vertex space. */
static void on_line(const scene *s, const double b[3], double u, double v[3], double w[3])
{
    const double q[3] = { b[0] * u, b[1] * u, b[2] * u };
    unbend(q, v);
    to_world(s, v, w);
}
static double g_hair = 0.5;   /* units: the floats' rounding */
/* 1: the sight line to b goes under the lowest ground before b, where ground is drawn for sure. *deep: by how much, at most. */
static int behind(const scene *s, const double b[3], double *deep)
{
    double v[3], w[3], lo = 0, hi = 1;
    for (int i = 0; i < 60; i++) {   /* its height falls, then rises */
        const double m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
        double h1, h2;
        on_line(s, b, m1, v, w); h1 = w[1];
        on_line(s, b, m2, v, w); h2 = w[1];
        if (h1 < h2) hi = m2; else lo = m1;
    }
    const double at = (lo + hi) / 2;
    on_line(s, b, at, v, w);
    *deep = s->ground.lowest - w[1];
    if (!(*deep > -g_hair)) return 0;
    if (!(at < 0.99999) && !(*deep > 5)) return 0;
    lo = 0; hi = at;
    for (int i = 0; i < 40; i++) { const double m = (lo + hi) / 2; on_line(s, b, m, v, w); if (w[1] > s->ground.lowest + g_hair) lo = m; else hi = m; }
    on_line(s, b, hi, v, w);
    for (int h = 0; h < s->ground.holes; h++)   /* step 10: is it through a hole that it gets there? */
        for (int i = 0; i <= 600; i++) {
            on_line(s, b, hi * i / 600, v, w);
            const ff7_wc_bounds *o = &s->ground.hole[h];
            const double hx = w[0] - FF7_WH_WORLD_X * floor((w[0] - o->min[0]) / FF7_WH_WORLD_X), hz = w[2] - FF7_WH_WORLD_Z * floor((w[2] - o->min[2]) / FF7_WH_WORLD_Z);
            if (hx <= o->max[0] && hz <= o->max[2] && w[1] >= o->min[1] && w[1] <= o->max[1]) return 0;
        }
    on_line(s, b, hi, v, w);
    /* FFNx's own tests on a piece of ground there, and the copies of the world */
    const double dx = w[0] - s->player[0], dz = w[2] - s->player[1];
    if (!(v[2] > 0) || fabs(v[0]) > 175000 || fabs(v[1]) > 175000 || sqrt(dx * dx + dz * dz) + 1.4142 * s->ground.half > 275000) return 0;
    return w[0] > -FF7_WH_WORLD_X && w[0] < 2 * FF7_WH_WORLD_X && w[2] > -FF7_WH_WORLD_Z && w[2] < 2 * FF7_WH_WORLD_Z;
}
static int in_headings(const scene *s, const double b[3])
{
    for (int i = 0; i < 2; i++) if (s->view.p[i].n[0] * b[0] + s->view.p[i].n[2] * b[2] < 0) return 0;
    return b[2] > 0;
}
static double pull(void) { const int k = rand() % 3; return k == 0 ? 0 : k == 1 ? SLIP : -SLIP; }

/* ---- the constants ---- */
static int test_flat(void)
{
    double worst = 0, lost = 0;
    for (int n = 0; n < 400000; n++) {   /* steps 7 and 8: a triangle, bent at its corners, against the same one unbent */
        const double reach = n % 2 ? 0.8 : 1.5, a = span(0.001, reach) * R, f = span(-3.14, 3.14), size = pow(10, span(1, 4.3)), c[3] = { a * sin(f), span(-60000, 30000), a * cos(f) };
        double p[3][3], b[3][3], l = 0;
        int far_ = 0;
        for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) p[i][k] = c[k] + span(-size, size);
        for (int i = 0; i < 3; i++) {
            const int j = (i + 1) % 3;
            const double e = pow(p[i][0] - p[j][0], 2) + pow(p[i][1] - p[j][1], 2) + pow(p[i][2] - p[j][2], 2);
            if (e > l) l = e;
            if (hypot(p[i][0], p[i][2]) > reach * R) far_ = 1;
        }
        if (far_ || l > (double)FF7_WH_EDGE * FF7_WH_EDGE) continue;
        double t[3] = { rnd(), rnd(), rnd() }, sum = t[0] + t[1] + t[2], q[3] = { 0, 0, 0 }, flat[3] = { 0, 0, 0 }, u[3];
        for (int slip = 0; slip < 2; slip++) {
            memset(q, 0, sizeof q);
            memset(flat, 0, sizeof flat);
            for (int i = 0; i < 3; i++) {
                bend(p[i], slip ? pull() : 0, slip ? pull() : 0, b[i]);
                for (int k = 0; k < 3; k++) { q[k] += t[i] / sum * b[i][k]; flat[k] += t[i] / sum * p[i][k]; }
            }
            unbend(q, u);
            const double off = sqrt(pow(u[0] - flat[0], 2) + pow(u[1] - flat[1], 2) + pow(u[2] - flat[2], 2)), room = l * FF7_WH_FLAT;
            if (!slip) { if (l > 1e6 && off / room > worst) worst = off / room; CHECK(off <= room + 1e-3, "a flat triangle is off by %f, room %f (edge %f, angle %f)", off, room, sqrt(l), a / R); }
            else {
                const double pad = n % 2 ? FF7_WH_PAD_GROUND : FF7_WH_PAD_BOX;
                if (off / (room + pad) > lost) lost = off / (room + pad);
                CHECK(off <= room + pad, "with a GPU's sine it is off by %f, room %f", off, room + pad);
            }
        }
    }
    CHECK(worst > 0.3 && lost > 0.8, "the rooms are far too large (%f, %f)", worst, lost);
    printf("  flat triangles: at most %.2f of their room; with a GPU's sine %.2f\n", worst, lost);
    return 0;
}

/* ---- boxes ---- */
typedef struct { int tried, dropped, could, dropped_of_could; } tally;

static int one_box(const scene *s, const ff7_wh_table *t, const ff7_wc_bounds *b, const float m[16], double edge, tally *n)
{
    ff7_wc_box q;
    ff7_wc_place(&q, b, m);
    const float pad = (float)(edge * edge) * FF7_WH_FLAT;
    const int gone = ff7_wh_hidden(t, &q, b->max[1], pad);
    n->tried++;
    n->dropped += gone;
    double least = 1e9;   /* of all points looked at: how deep their sight lines go */
    int seen_any = 0;
    for (int i = 0; i < 8 + 27 + (gone ? 60 : 12); i++) {
        double p[3][3], bent[3] = { 0, 0, 0 }, v[3], o[3], deep;
        const int flat = i >= 35 && gone;   /* flat triangles between points of the box no further apart than `edge` */
        double wt[3] = { 1, 0, 0 };
        for (int c = 0; c < (flat ? 3 : 1); c++)
            for (int k = 0; k < 3; k++) {
                const double x = i < 8 ? (i >> k) & 1 : i < 35 ? ((i - 8) / (k == 0 ? 1 : k == 1 ? 3 : 9) % 3) / 2.0 : rnd() < 0.4 ? (rnd() < 0.5 ? 0 : 1) : rnd();
                p[c][k] = b->min[k] + x * ((double)b->max[k] - b->min[k]);
            }
        if (flat) {
            for (int c = 1; c < 3; c++) {
                double l = 0;
                for (int k = 0; k < 3; k++) l += pow(p[c][k] - p[0][k], 2);
                l = sqrt(l);
                if (l > edge / 2) for (int k = 0; k < 3; k++) p[c][k] = p[0][k] + (p[c][k] - p[0][k]) * (edge / 2 / l);
            }
            double sum = 0;
            for (int c = 0; c < 3; c++) sum += wt[c] = rnd();
            for (int c = 0; c < 3; c++) wt[c] /= sum;
        }
        for (int c = 0; c < (flat ? 3 : 1); c++) {
            to_view(m, p[c], v);
            bend(v, gone ? pull() : 0, gone ? pull() : 0, o);
            for (int k = 0; k < 3; k++) bent[k] += wt[c] * o[k];
        }
        if (!in_headings(s, bent)) continue;
        seen_any = 1;
        const int hid = behind(s, bent, &deep);
        if (gone) {
            CHECK(hid, "a piece is dropped, but its point %d (%.0f %.0f %.0f) can be seen: its line is %.1f under the lowest ground at most; box %.0f..%.0f %.0f..%.0f %.0f..%.0f edge %.0f, eye %.0f %.0f %.0f",
                  i, p[0][0], p[0][1], p[0][2], deep, b->min[0], b->max[0], b->min[1], b->max[1], b->min[2], b->max[2], edge, s->eye[0], s->eye[1], s->eye[2]);
        } else if (!hid) least = -1;
        if (deep < least) least = deep;
    }
    if (!gone && !seen_any) return 0;
    if (gone || least > 700) { n->could++; n->dropped_of_could += gone; }   /* hidden with room to spare: worth dropping */
    return 0;
}

static void random_scene(scene *s, double *pitch)
{
    s->ground.lowest = (float)span(-2000, 0);
    s->ground.highest = s->ground.lowest + (float)span(500, 9000);
    s->ground.half = (float)span(1000, 16384);
    s->ground.covers = 1;
    s->ground.holes = 0;
    *pitch = rnd() < 0.8 ? span(0.02, 0.8) : span(0.8, 1.45);
    const double x = span(0, FF7_WH_WORLD_X), z = span(0, FF7_WH_WORLD_Z), yaw = span(-3.1416, 3.1416), away = pow(10, rnd() < 0.1 ? span(4.7, 5.2) : span(2.7, 4.7));
    s->player[0] = (float)x;
    s->player[1] = (float)z;
    look(s, x - sin(yaw) * cos(*pitch) * away, s->ground.lowest + pow(10, span(2.2, 4.6)), z - cos(yaw) * cos(*pitch) * away, yaw, *pitch, rnd() < 0.3 ? span(-0.4, 0.4) : 0, span(0.3, 0.75));
}

/* The table itself, without a box's rooms round it: a point as high as it allows, at each heading of the cell and its edges. */
static int test_table(void)
{
    static ff7_wh_table t;
    int looked = 0, steep = 0;
    g_hair = 0.15;
    for (int c = 0; c < 6000; c++) {
        scene s;
        double pitch;
        random_scene(&s, &pitch);
        ff7_wh_table_init(&t, &s.ground, &s.view, s.wv, s.player);
        if (!t.on) continue;
        for (int i = 0; i < 40; i++) {
            const int kind = rand() % 5;
            int cell = rand() % FF7_WH_CELLS;
            double v = t.v0 + (cell + (kind == 0 ? 0.002 : kind == 1 ? 0.998 : rnd())) / t.per_v;
            const double peak = s.wv[4] / s.wv[6];          /* the heading the world falls away to */
            if (kind == 4 && peak > t.v0 && (peak - t.v0) * t.per_v < FF7_WH_CELLS) { v = peak; cell = (int)((peak - t.v0) * t.per_v); }
            const double rows = span(1, FF7_WH_ROWS), d = rows * FF7_WH_STEP, l = 1 / sqrt(1 + v * v);
            const float h = ff7_wh_height(t.w[cell], (float)rows);
            if (!(h > 1) || h >= FF7_WH_BIG) continue;
            /* the point over that place of the view's level plane that is h over the lowest ground */
            double p[3] = { d * v * l, 0, d * l }, w[3], o[3], deep;
            to_world(&s, p, w);
            p[1] = (s.ground.lowest + h - w[1]) / s.wv[5];
            bend(p, 0, 0, o);
            CHECK(behind(&s, o, &deep), "the table allows %.1f at %.0f in cell %d, but its line is %.1f under the lowest ground (camera %d, pitch %.2f)", h, d, cell, deep, c, pitch);
            looked++;
            steep += pitch > 0.6;
        }
    }
    g_hair = 0.5;
    CHECK(looked > 20000 && steep > 1000, "only %d points looked at, %d of them of steep cameras", looked, steep);
    printf("  the table: %d points as high as it allows, all hidden\n", looked);
    return 0;
}

/* times: 1 in the test run; a larger number as the program's argument for a long search */
static int test_boxes(int times)
{
    static ff7_wh_table t;
    tally n = { 0, 0, 0, 0 }, tall = n, flat = n, seam = n, holed = n;
    int on = 0;
    for (int c = 0; c < 600 * times; c++) {
        scene s;
        double pitch;
        random_scene(&s, &pitch);
        if (c % 5 == 0) {   /* up to three places where the ground lets light through, most of them ahead */
            s.ground.holes = 1 + rand() % 3;
            for (int h = 0; h < s.ground.holes; h++) {
                const double d = span(3000, 90000), v = span(-0.8, 0.8), view[3] = { d * v, 0, d };
                double w[3];
                to_world(&s, view, w);
                w[0] -= FF7_WH_WORLD_X * floor(w[0] / FF7_WH_WORLD_X);
                w[2] -= FF7_WH_WORLD_Z * floor(w[2] / FF7_WH_WORLD_Z);
                ff7_wc_bounds *o = &s.ground.hole[h];
                ff7_wc_bounds_reset(o);
                ff7_wc_bounds_add(o, (float)w[0], s.ground.lowest + 200, (float)w[2]);
                ff7_wc_bounds_add(o, (float)(w[0] + span(500, 6000)), s.ground.lowest + 200 + (float)span(0, 3000), (float)(w[2] + span(500, 6000)));
            }
        }
        const int why = ff7_wh_table_init(&t, &s.ground, &s.view, s.wv, s.player);
        CHECK((why == FF7_WH_MADE) == t.on && why >= 0 && why < FF7_WH_REASONS && why != FF7_WH_ALPHA, "a table (%d) and a reason against it (%d)", t.on, why);
        on += t.on;
        if (!t.on) continue;
        for (int i = 0; i < 60; i++) {
            /* where: a heading in or near the picture, a distance; every fourth one with an edge on a seam of the table's cells */
            const int kind = i % 4;
            double v = t.v0 + (kind == 3 ? rand() % (FF7_WH_CELLS + 1) : span(-3, FF7_WH_CELLS + 3)) / t.per_v, d = span(10000, 330000);
            const double view[3] = { d * v / sqrt(1 + v * v), 0, d / sqrt(1 + v * v) };
            double w[3], half[3];
            to_world(&s, view, w);
            for (int k = 0; k < 3; k++) half[k] = pow(10, span(1, 4.2));
            if (kind == 1) { half[0] = span(5, 800); half[2] = span(5, 800); half[1] = span(500, s.ground.highest - s.ground.lowest) / 2; }   /* a tower */
            else if (kind == 2) half[1] = span(0, 60);                                                                                    /* a plate */
            const double tallest = s.ground.highest - s.ground.lowest - FF7_WH_PAD_GROUND;
            half[1] = fmin(half[1], tallest / 2);
            const double low = s.ground.lowest + FF7_WH_PAD_GROUND + (rnd() < 0.5 ? 0 : span(0, tallest - 2 * half[1]));
            ff7_wc_bounds b;
            ff7_wc_bounds_reset(&b);
            for (int e = 0; e < 2; e++) ff7_wc_bounds_add(&b, (float)(w[0] + (e ? half[0] : -half[0])), (float)(low + (e ? 2 * half[1] : 0)), (float)(w[2] + (e ? half[2] : -half[2])));
            const double edge = fmin(rnd() < 0.5 ? 1500 : 20000, 2 * sqrt(half[0] * half[0] + half[1] * half[1] + half[2] * half[2]));
            /* the same box as another copy of the world has it */
            float m[16];
            const double dx = (rand() % 3 - 1) * FF7_WH_WORLD_X, dz = (rand() % 3 - 1) * FF7_WH_WORLD_Z;
            copy_matrix(&s, dx, dz, m);
            b.min[0] -= (float)dx; b.max[0] -= (float)dx; b.min[2] -= (float)dz; b.max[2] -= (float)dz;
            if (one_box(&s, &t, &b, m, edge, s.ground.holes ? &holed : kind == 1 ? &tall : kind == 2 ? &flat : kind == 3 ? &seam : &n)) { printf("  camera %d box %d, pitch %.2f\n", c, i, pitch); return 1; }
        }
    }
    const tally *all[5] = { &n, &tall, &flat, &seam, &holed };
    static const char *const name[5] = { "boxes", "towers", "plates", "on a seam", "ground with holes" };
    CHECK(on > 350 * times, "the table is made for %d of %d cameras only", on, 600 * times);
    for (int i = 0; i < 5; i++) {
        printf("  %s: %d tried, %d dropped; of %d hidden with 700 units to spare %d\n", name[i], all[i]->tried, all[i]->dropped, all[i]->could, all[i]->dropped_of_could);
        CHECK(all[i]->dropped > 500 * times, "too few dropped to say anything");
        CHECK(all[i]->dropped_of_could > all[i]->could * (i == 4 ? 0.80 : i == 0 || i == 3 ? 0.93 : 0.97), "the bound is too loose: %d of %d", all[i]->dropped_of_could, all[i]->could);
    }
    return 0;
}

/* The usual game cameras: what must go, and what must stay. */
static int test_known(void)
{
    static ff7_wh_table t;
    scene s;
    s.player[0] = 150000; s.player[1] = 110000;
    s.ground.lowest = -900; s.ground.highest = 4000; s.ground.half = 4096; s.ground.covers = 1; s.ground.holes = 0;
    const double p = 20 * 3.14159265 / 180;
    look(&s, 150000, 500 + 10000 * sin(p), 110000 - 10000 * cos(p), 0, p, 0, 0.5386);
    const int usual = ff7_wh_table_init(&t, &s.ground, &s.view, s.wv, s.player);
    CHECK(t.on && usual == FF7_WH_MADE, "no table for the usual camera: %s", ff7_wh_reason(usual));
    const struct { float z, top; int gone; } at[] = { { 120000, 500, 0 }, { 140000, 500, 0 }, { 160000, 500, 0 }, { 250000, 500, 1 }, { 300000, 500, 1 }, { 180000, 4000, 0 }, { 300000, 4000, 1 } };
    for (unsigned i = 0; i < sizeof at / sizeof *at; i++) {
        ff7_wc_bounds b;
        ff7_wc_box q;
        ff7_wc_bounds_reset(&b);
        ff7_wc_bounds_add(&b, 148000, -700, at[i].z);
        ff7_wc_bounds_add(&b, 152000, at[i].top, at[i].z + 4000);
        ff7_wc_place(&q, &b, s.wv);
        CHECK(ff7_wh_hidden(&t, &q, b.max[1], 10) == at[i].gone, "a piece %.0f ahead, %.0f high: expected %s", at[i].z - 110000, at[i].top, at[i].gone ? "gone" : "kept");
        CHECK(!ff7_wh_hidden(&t, &q, b.max[1], FF7_WH_BIG), "a piece whose edges are not known is kept");
        CHECK(!ff7_wh_hidden(&t, &q, 1.0e6f, 10), "a piece higher than the table knows is kept");
        CHECK(!ff7_wh_hidden(&t, &q, NAN, 10) && !ff7_wh_hidden(&t, &q, b.max[1], NAN), "not a number: kept");
        ff7_wc_box odd = q;
        odd.whole = 1;
        CHECK(!ff7_wh_hidden(&t, &odd, b.max[1], 10), "bounds not known: kept");
        odd = q;
        odd.c[2] = NAN;
        CHECK(!ff7_wh_hidden(&t, &odd, b.max[1], 10), "a place that is no number: kept");
        ff7_wh_table off = t;
        off.on = 0;
        CHECK(!ff7_wh_hidden(&off, &q, b.max[1], 10), "no table: kept");
    }
    /* a hole ahead, nearer than the horizon, opens its own headings only; one behind the horizon or the camera none */
    for (int i = 0; i < 5; i++) {
        static const float hole[5][2] = { { 149000, 130000 }, { 130000, 130000 }, { 149000, 230000 }, { 149000, 60000 }, { 149000, 99600 } };
        scene h = s;
        h.ground.holes = 1;
        ff7_wc_bounds_reset(&h.ground.hole[0]);
        ff7_wc_bounds_add(&h.ground.hole[0], hole[i][0], 0, hole[i][1]);
        ff7_wc_bounds_add(&h.ground.hole[0], hole[i][0] + 2000, 500, hole[i][1] + 2000);
        ff7_wh_table_init(&t, &h.ground, &h.view, h.wv, h.player);
        ff7_wc_bounds b;
        ff7_wc_box q;
        ff7_wc_bounds_reset(&b);
        ff7_wc_bounds_add(&b, 148000, -700, 250000);
        ff7_wc_bounds_add(&b, 152000, 500, 254000);
        ff7_wc_place(&q, &b, h.wv);
        CHECK(ff7_wh_hidden(&t, &q, b.max[1], 10) == (i != 0 && i != 4), "hole %d", i);   /* the last: under the camera */
    }
    /* how far ground is sure to be drawn: each limit in turn */
    const float mid[2] = { 150000, 110000 }, north[2] = { 150000, -150000 }, south[2] = { 150000, 400000 }, west[2] = { -200000, 110000 }, east[2] = { 500000, 110000 }, away[2] = { 150000, 210000 };
#define REACH(eye, player, drop, cp, tilt) ff7_wh_reach(eye, player, 10000, drop, 5000, cp, tilt)
    CHECK(fabsf(REACH(mid, mid, 5000, 0.94f, 0.34f) - 175000) < 1, "FFNx's 175,000 to a side");
    CHECK(fabsf(REACH(mid, away, 5000, 0.94f, 0.34f) - 160000) < 1, "its 275,000 from the player, 100,000 away, and a piece's own size");
    CHECK(fabsf(REACH(north, north, 5000, 0.94f, 0.34f) - 79376) < 1 && fabsf(REACH(south, south, 5000, 0.94f, 0.34f) - 58752) < 1, "the copies end to the north and south");
    CHECK(fabsf(REACH(west, west, 5000, 0.94f, 0.34f) - 94912) < 1 && fabsf(REACH(east, east, 5000, 0.94f, 0.34f) - 89824) < 1, "and to the west and east");
    CHECK(fabsf(REACH(mid, mid, 5000, 0.5f, 0.87f) - 77000 / 0.87f) < 1, "its 175,000 up and down, for a steep camera");
    const float nowhere[2] = { NAN, 0 };
    CHECK(REACH(nowhere, mid, 5000, 0.94f, 0.34f) == 0 && REACH(mid, mid, NAN, 0.94f, 0.34f) == 0 && REACH(mid, mid, 200000, 0.94f, 0.34f) == 0, "no distance");
    return 0;
}

/* Every way out of ff7_wh_table_init without a table, and what it says. */
static int refused(const scene *o, int why, const char *what)
{
    static ff7_wh_table t;
    t.on = 1;   /* the last frame's */
    const int got = ff7_wh_table_init(&t, &o->ground, &o->view, o->wv, o->player);
    CHECK(!t.on && got == why, "%s: table %d, reason %d (%s), not %d (%s)", what, t.on, got, ff7_wh_reason(got), why, ff7_wh_reason(why));
    return 0;
}
static int test_reasons(void)
{
    scene s;
    s.player[0] = 150000; s.player[1] = 110000;
    s.ground.lowest = -900; s.ground.highest = 4000; s.ground.half = 4096; s.ground.covers = 1; s.ground.holes = 0;
    const double p = 20 * 3.14159265 / 180;
    look(&s, 150000, 500 + 10000 * sin(p), 110000 - 10000 * cos(p), 0, p, 0, 0.5386);
    static ff7_wh_table t;
    t.on = 0;
    CHECK(ff7_wh_table_init(&t, &s.ground, &s.view, s.wv, s.player) == FF7_WH_MADE && t.on, "a good camera");
#define REFUSED(why, what, ...) do { scene o = s; __VA_ARGS__; if (refused(&o, why, what)) return 1; } while (0)
    REFUSED(FF7_WH_NO_GROUND, "ground with holes", o.ground.covers = 0);
    REFUSED(FF7_WH_NO_BEND, "a world without a bend", o.view.radius = 0);
    REFUSED(FF7_WH_NO_BEND, "another bend", o.view.radius *= 1.5f);
    REFUSED(FF7_WH_NOT_A_TURN, "a matrix with a scale", for (int i = 0; i < 12; i++) if (i % 4 < 3) o.wv[i] *= 1.1f);
    REFUSED(FF7_WH_NOT_A_TURN, "a slanted matrix", for (int k = 0; k < 3; k++) o.wv[4 + k] = o.wv[4 + k] * 0.9998f + o.wv[k] * 0.02f);
    REFUSED(FF7_WH_NOT_A_TURN, "a matrix that is no number", o.wv[5] = NAN);
    REFUSED(FF7_WH_STEEP, "a camera that looks straight down", look(&o, 150000, 9000, 110000, 0, 1.55, 0, 0.5386));
    REFUSED(FF7_WH_STEEP, "a camera upside down", look(&o, 150000, 9000, 110000, 0, p, 3.1, 0.5386));
    REFUSED(FF7_WH_UNDER, "a camera under the lowest ground", o.ground.lowest = 20000; o.ground.highest = 25000);
    REFUSED(FF7_WH_UNDER, "a camera that is nowhere", o.wv[13] = NAN);
    REFUSED(FF7_WH_TALL, "a mesh too tall", o.ground.highest = 2.0e6f);
    REFUSED(FF7_WH_TALL, "a mesh whose height is no number", o.ground.highest = NAN);
    REFUSED(FF7_WH_SIDES, "a left side that is not through the camera's axis", o.view.p[0].axis = 0);
    REFUSED(FF7_WH_SIDES, "a right side that is not", o.view.p[1].axis = 0);
    REFUSED(FF7_WH_SIDES, "a side that is the camera's own plane", o.view.p[1].n[0] = 0);
    REFUSED(FF7_WH_WIDTH, "a picture without a width", o.view.p[1] = o.view.p[0]);
    REFUSED(FF7_WH_WIDTH, "a picture almost half way round", look(&o, 150000, 4000, 110000, 0, p, 0, 15));
    REFUSED(FF7_WH_REACH, "a camera too far from the player for any ground to be drawn", o.player[0] = 600000);
    REFUSED(FF7_WH_REACH, "a player who is nowhere", o.player[1] = NAN);
    /* the words: each reason has its own */
    for (int i = 0; i < FF7_WH_REASONS; i++) {
        CHECK(ff7_wh_reason(i)[0], "reason %d has no words", i);
        for (int k = 0; k < i; k++) CHECK(strcmp(ff7_wh_reason(i), ff7_wh_reason(k)), "reasons %d and %d say the same", i, k);
    }
    CHECK(!strcmp(ff7_wh_reason(-1), ff7_wh_reason(FF7_WH_REASONS)) && ff7_wh_reason(-1)[0], "a number that is no reason");
    /* said once: a line for each new one, none for a good camera, and again after a load */
    uint32_t said = 0;
    CHECK(!ff7_wh_say(&said, FF7_WH_NO_GROUND), "missing ground is said by the look at the load");
    CHECK(ff7_wh_say(&said, FF7_WH_MADE) && !ff7_wh_say(&said, FF7_WH_MADE), "the table's first use, once");
    CHECK(ff7_wh_say(&said, FF7_WH_UNDER) && !ff7_wh_say(&said, FF7_WH_UNDER) && ff7_wh_say(&said, FF7_WH_ALPHA) && !ff7_wh_say(&said, FF7_WH_UNDER) && !ff7_wh_say(&said, FF7_WH_MADE), "each reason, once");
    said = 0;
    CHECK(ff7_wh_say(&said, FF7_WH_UNDER) && ff7_wh_say(&said, FF7_WH_MADE), "after a load again");
    return 0;
}

/* ---- closed ground ---- */
static int g_near;
enum { N = 48 };   /* cells of the made-up world, 6,144 x 4,779 units */
static float height(int i, int j) { i = (i + N) % N; j = (j + N) % N; return (float)((i * 7919 + j * 104729) % 1700); }
typedef struct { int leave_out, flip, sides, cliff, wall, shift; } world;
static int missing_in(const world *w, int way, const ff7_wc_bounds *part)
{
    static ff7_wh_cover c;
    const float sx = FF7_WH_WORLD_X / N, sz = FF7_WH_WORLD_Z / N, off = w->shift ? -20000.0f : 0;
    ff7_wh_cover_start(&c, way, part);
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            float p[4][3];
            const int id = i * N + j, high = w->cliff && i >= 10 && i < 20;
            for (int k = 0; k < 4; k++) {
                p[k][0] = off + (i + (k & 1)) * sx;
                p[k][2] = off + (j + (k >> 1)) * sz;
                p[k][1] = high ? 3000 : w->cliff ? 0 : height(i + (k & 1), j + (k >> 1));
            }
            if (id == w->leave_out) continue;
            const int f = id == w->flip;   /* the front: from above, x towards z */
            ff7_wh_cover_add(&c, p[0], p[f ? 3 : 1], p[f ? 1 : 3], w->sides);
            ff7_wh_cover_add(&c, p[0], p[f ? 2 : 3], p[f ? 3 : 2], w->sides);
            if (w->wall && (i == 10 || i == 20)) {   /* the cliff's two walls, seen from the low side */
                const float x = i * sx + off, lo[2][3] = { { x, 0, p[0][2] }, { x, 0, p[2][2] } }, hi[2][3] = { { x, 3000, p[0][2] }, { x, 3000, p[2][2] } };
                const float *a = lo[0], *b = hi[0], *d = hi[1], *e = lo[1];
                if (i == 10) { ff7_wh_cover_add(&c, a, b, d, 1); ff7_wh_cover_add(&c, a, d, e, 1); }
                else { ff7_wh_cover_add(&c, a, d, b, 1); ff7_wh_cover_add(&c, a, e, d, 1); }
            }
        }
    return ff7_wh_cover_missing(&c);
}
static int missing(const world *w, int way) { return missing_in(w, way, NULL); }
static int test_cover(void)
{
    const world whole = { -1, -1, 1, 0, 0, 0 };
    for (int way = 0; way < FF7_WH_COVER_WAYS; way++) {
        world w = whole;
        CHECK(missing(&w, way) == 0, "a closed world seen the way %d misses %d", way, missing(&w, way));
        w.shift = 1;
        CHECK(missing(&w, way) == 0, "pieces over the world's edge wrap round it (%d missing)", missing(&w, way));
        w = whole;
        w.leave_out = 1000;
        CHECK(missing(&w, way) > 50, "a missing piece is found the way %d", way);
        w = whole;
        w.flip = 1000;
        CHECK(missing(&w, way) > 50, "a piece seen from behind only is no ground");
        w.sides = 2;
        CHECK(missing(&w, way) == 0, "unless both its sides are drawn");
    }
    world w = whole;
    w.cliff = 1;
    CHECK(missing(&w, 0) == 0 && missing(&w, 3) == 0, "from above a cliff without walls looks closed");
    CHECK(missing(&w, 1) > 100 && missing(&w, 2) > 100, "tilted, the missing walls show (%d, %d)", missing(&w, 1), missing(&w, 2));
    w.wall = 1;
    for (int way = 0; way < FF7_WH_COVER_WAYS; way++) CHECK(missing(&w, way) == 0, "with its walls it is closed (%d: %d)", way, missing(&w, way));
    /* a part of the map, looked at closely */
    w = whole;
    w.leave_out = 0;   /* the cell at the map's corner */
    for (int way = 0; way < FF7_WH_COVER_WAYS; way++) {
        const float sx = FF7_WH_WORLD_X / N, sz = FF7_WH_WORLD_Z / N;
        ff7_wc_bounds b;
        ff7_wc_bounds_reset(&b);
        ff7_wc_bounds_add(&b, sx * 0.4f, height(0, 0), sz * 0.4f);
        ff7_wc_bounds_add(&b, sx * 0.4f + 20, height(0, 0) + 20, sz * 0.4f + 20);
        CHECK(missing_in(&w, way, &b) > (way ? 0 : 1000), "a small place in the missing cell, the way %d", way);
        CHECK(missing_in(&whole, way, &b) == 0, "the same place with its ground, the way %d", way);
        for (int far_ = 0; far_ < 2; far_++) {   /* over the map's edge: the other side's ground is there */
            ff7_wc_bounds_reset(&b);
            ff7_wc_bounds_add(&b, (far_ ? FF7_WH_WORLD_X : 0) - 900, 0, (far_ ? FF7_WH_WORLD_Z : 0) - 900);
            ff7_wc_bounds_add(&b, (far_ ? FF7_WH_WORLD_X : 0) + 900, 1700, (far_ ? FF7_WH_WORLD_Z : 0) + 900);
            CHECK(missing_in(&whole, way, &b) == 0, "over the edge, the way %d: %d missing", way, missing_in(&whole, way, &b));
            CHECK(missing_in(&w, way, &b) > 100, "over the edge, the corner missing");
        }
        /* a box that is not near has nothing in the place */
        static ff7_wh_cover one;
        for (int k = 0; k < 4000; k++) {
            const float x = (float)span(-9000, FF7_WH_WORLD_X), z = (float)span(-9000, FF7_WH_WORLD_Z), y = (float)span(-1000, 4000);
            float v[3][3];
            ff7_wc_bounds o;
            ff7_wc_bounds_reset(&b);
            ff7_wc_bounds_add(&b, k % 2 ? 2000 : 291000, 0, k % 2 ? 100000 : 3000);
            ff7_wc_bounds_add(&b, k % 2 ? 32000 : 293000, 900, k % 2 ? 140000 : 5000);
            ff7_wc_bounds_reset(&o);
            for (int q = 0; q < 3; q++) { v[q][0] = x + (float)span(0, 20000); v[q][1] = y + (float)span(0, 3000); v[q][2] = z + (float)span(0, 20000); ff7_wc_bounds_add(&o, v[q][0], v[q][1], v[q][2]); }
            ff7_wh_cover_start(&one, way, &b);
            const int near = ff7_wh_cover_near(&one, &o);
            ff7_wh_cover_add(&one, v[0], v[1], v[2], 2);
            CHECK(near || ff7_wh_cover_missing(&one) == 32 * 32, "a triangle in the place, but its box is not near");
            g_near += near;
        }
        ff7_wc_bounds_reset(&b);
        ff7_wc_bounds_add(&b, 90000, 100, 90000);
        ff7_wc_bounds_add(&b, 90000, 900, 91000);   /* a wall: no width */
        CHECK(missing_in(&w, way, &b) == 0, "a thin wall on whole ground, the way %d", way);
    }
    CHECK(g_near > 300 && g_near < 10000, "%d of 20000 near", g_near);
    static ff7_wh_cover c;
    ff7_wh_cover_start(&c, 0, NULL);
    const float a[3] = { 0, 0, 0 }, b[3] = { 1e30f, 0, 0 }, d[3] = { 0, 0, 1e30f }, e[3] = { NAN, 0, 1 }, f[3] = { INFINITY, 0, 1 };
    ff7_wh_cover_add(&c, a, b, d, 1);
    ff7_wh_cover_add(&c, a, e, d, 1);
    ff7_wh_cover_add(&c, a, b, f, 2);
    CHECK(ff7_wh_cover_missing(&c) == FF7_WH_COVER_X * FF7_WH_COVER_Z, "triangles without a sensible size are no ground");
    return 0;
}

int main(int argc, char **argv)
{
    const int times = argc > 1 && atoi(argv[1]) > 0 ? atoi(argv[1]) : 1;
    srand(28 + times);
    if (test_flat() || test_cover() || test_known() || test_reasons() || test_table() || test_boxes(times)) return 1;
    printf("test_world_horizon: ok (%d checks)\n", g_checks);
    return 0;
}
