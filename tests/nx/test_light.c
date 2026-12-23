/* test_light.c - src/host/ff7_light.h: the CPU side of FFNx's lights (S1c Tasks 23 and 24). Built and run by
 * tools/test_nx_pure.sh. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ff7_light.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define NEAR(a, b, e) CHECK(fabs((double)(a) - (double)(b)) <= (e))

static double rnd(void)
{
    static unsigned long long s = 88172645463325252ull;
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return (double)(s >> 11) / 9007199254740992.0;
}

/* ---- Task 23: the world map's model lights under an external mesh's camera ---- */
/* The shader (FFNx.vert): worldNormal = invViewMatrix * (view-space normal), and each light is dot(worldNormal, dir). */
static double shader_dot(const float inv_view[16], const float n_view[3], const float dir[3])
{
    double w[3];
    for (int j = 0; j < 3; j++) w[j] = n_view[0] * inv_view[j] + n_view[1] * inv_view[4 + j] + n_view[2] * inv_view[8 + j];
    return w[0] * dir[0] + w[1] * dir[1] + w[2] * dir[2];
}
static void rigid_inverse(const float m[16], float o[16])   /* a rotation's: its transpose */
{
    memset(o, 0, 16 * sizeof(float));
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) o[4 * i + j] = m[4 * j + i];
    o[15] = 1;
}
static void camera(float m[16], double yaw, double down)   /* the external mesh's view matrix: world y up, view y down the screen */
{
    const double cy = cos(yaw), sy = sin(yaw), cd = cos(down), sd = sin(down);
    const double right[3] = { -cy, 0, sy }, fwd[3] = { sy * cd, -sd, cy * cd }, dn[3] = { -sy * sd, -cd, -cy * sd };
    memset(m, 0, 16 * sizeof(float));
    for (int i = 0; i < 3; i++) { m[4 * i] = (float)right[i]; m[4 * i + 1] = (float)dn[i]; m[4 * i + 2] = (float)fwd[i]; }
    m[12] = 1234; m[13] = -567; m[14] = 8910;
    m[15] = 1;
}
static int test_view_lights(void)
{
    /* the game's own light on the world map: from above in the picture (view y is down) */
    const float game[3] = { -0.375f, -0.817627f, 0.448975f }, up_face[3] = { 0, -1, 0 };
    float v[16], iv[16], d[3], id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    for (int k = 0; k < 1000; k++) {
        const float n[3] = { (float)(rnd() * 2 - 1), (float)(rnd() * 2 - 1), (float)(rnd() * 2 - 1) };
        camera(v, rnd() * 6.28, 0.2 + rnd());
        rigid_inverse(v, iv);
        ff7_light_view_dir(v, game, d);
        /* whatever the mesh's camera, the shader's result is the stock map's, whose view matrix is the identity */
        NEAR(shader_dot(iv, n, d), shader_dot(id, n, game), 2e-6);
        CHECK(shader_dot(iv, up_face, d) > 0.8);
    }
    /* without the turn the same light comes from below: what this is for */
    camera(v, 3.14159265, 0.785);   /* the save's own heading */
    rigid_inverse(v, iv);
    CHECK(shader_dot(iv, up_face, game) < -0.8);
    ff7_light_view_dir(id, game, d);
    for (int j = 0; j < 3; j++) CHECK(d[j] == game[j]);
    return 0;
}

/* ---- Task 24: the knob, the turns, the choice of program ---- */
static void test_knob(void)
{
    int bad;
    CHECK(ff7_knob(NULL, 1, &bad) == FF7_KNOB_ON && !bad);
    CHECK(ff7_knob("", 0, &bad) == FF7_KNOB_OFF && !bad);
    CHECK(ff7_knob("0", 1, &bad) == FF7_KNOB_OFF && !bad);
    CHECK(ff7_knob("1", 0, &bad) == FF7_KNOB_ON && !bad);
    CHECK(ff7_knob("alt", 1, &bad) == FF7_KNOB_ALT && !bad);
    CHECK(ff7_knob("yes", 1, &bad) == FF7_KNOB_ON && bad);
    CHECK(ff7_knob("2", 0, &bad) == FF7_KNOB_OFF && bad);
    /* a size the player chose, or none */
    CHECK(ff7_lite_map_size(0, 1024) == 1024 && ff7_lite_map_size(-1, 1024) == 1024);
    CHECK(ff7_lite_map_size(4096, 1024) == 4096 && ff7_lite_map_size(2048, 1024) == 2048 && ff7_lite_map_size(1024, 1024) == 1024);
    CHECK(ff7_lite_map_size(99999, 1024) == 16384 && ff7_lite_map_size(1, 1024) == 256);
    static const struct { long chosen; const char *text; } c[] = { { 0, "" }, { -5, "" }, { 2048, ", the size chosen" }, { 256, ", the size chosen" },
        { 99999, ", not the 99999 chosen: 256 to 16384 are possible" }, { 64, ", not the 64 chosen: 256 to 16384 are possible" } };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        char text[80];
        ff7_lite_map_size_text(text, sizeof text, c[i].chosen, ff7_lite_map_size((int)c[i].chosen, 1024));
        CHECK(!strcmp(text, c[i].text));
    }
}
static void test_alt(void)
{
    ff7_turn a = { 0, 1 };
    int frames = 0;
    while (!ff7_turn_frame(&a, 20, 1)) frames++;
    CHECK(frames == 499 && !a.on);                       /* 10 s of 20 ms frames */
    for (int i = 0; i < 5000; i++) CHECK(!ff7_turn_frame(&a, 20, 0));   /* menus and films do not count */
    CHECK(!ff7_turn_frame(&a, 60000, 1) && a.ms == FF7_TURN_FRAME_MS);   /* nor does a long load */
    for (frames = 1; !ff7_turn_frame(&a, 100, 1); frames++) { }
    CHECK(frames == 99 && a.on);
}

static ff7_lite_ask plain_draw(void)
{
    ff7_lite_ask a = { 0 };
    a.per_pixel = 1;
    a.textured = 1;
    a.alpha_func = FF7_LITE_ALWAYS;
    return a;
}
static void test_choice(void)
{
    ff7_lite_ask a = plain_draw();
    CHECK(ff7_lite_why_full(&a) == FF7_LITE_TAKES);
    a.textured = 0;
    CHECK(ff7_lite_why_full(&a) == FF7_LITE_TAKES);
#define ONE(field, value, reason) do { a = plain_draw(); a.field = value; CHECK(ff7_lite_why_full(&a) == reason); } while (0)
    ONE(tl, 1, FF7_LITE_2D);
    ONE(fb_texture, 1, FF7_LITE_FB_TEXTURE);
    /* maps alone never send a draw to the full program: it is drawn without them, and that is said */
    ONE(normal_map, 1, FF7_LITE_TAKES);
    ONE(pbr_map, 1, FF7_LITE_TAKES);
    ONE(ibl, 1, FF7_LITE_TAKES);
    ONE(debug, 1, FF7_LITE_DEBUG);
    ONE(facial, 1, FF7_LITE_FACIAL);
    ONE(kawai, 1, FF7_LITE_KAWAI);
    ONE(per_pixel, 0, FF7_LITE_GAME_LIGHTS);
    static const int takes[8] = { 0, 0, 0, 0, 1, 0, 1, 1 };   /* never less equal lequal greater notequal gequal always */
    for (int f = 0; f < 8; f++) {
        a = plain_draw();
        a.alpha_test = 1;
        a.alpha_func = f;
        a.alpha_ref = 0.5f;
        CHECK(ff7_lite_why_full(&a) == (takes[f] ? FF7_LITE_TAKES : FF7_LITE_ALPHA_TEST));
        a.alpha_test = 0;
        CHECK(ff7_lite_why_full(&a) == FF7_LITE_TAKES);    /* the function of a test that is off */
        a.alpha_test = 1;
        a.textured = 0;
        CHECK(ff7_lite_why_full(&a) == FF7_LITE_TAKES);    /* only a texture's alpha is tested */
    }
    a = plain_draw();
    CHECK(ff7_lite_left_out(&a) == 0);
    a.normal_map = 1;
    CHECK(ff7_lite_left_out(&a) == 1 << FF7_LITE_MAP_NORMAL);
    a.pbr_map = a.ibl = 1;
    CHECK(ff7_lite_left_out(&a) == (1 << FF7_LITE_MAP_NORMAL | 1 << FF7_LITE_MAP_PBR | 1 << FF7_LITE_MAP_IBL));
    a.facial = 1;                                            /* another reason still counts beside them */
    CHECK(ff7_lite_why_full(&a) == FF7_LITE_FACIAL);
    for (int m = 0; m < FF7_LITE_MAPS; m++) {
        CHECK(strlen(ff7_lite_map_name(m)) > 3);
        for (int k = 0; k < m; k++) CHECK(strcmp(ff7_lite_map_name(m), ff7_lite_map_name(k)));
    }
    CHECK(!strcmp(ff7_lite_map_name(-1), "?") && !strcmp(ff7_lite_map_name(FF7_LITE_MAPS), "?"));
    /* who draws with the maps, in the lean set's turn and over the run (which decides whether their files are read) */
    CHECK(ff7_lite_maps_drawn(0, 0) && ff7_lite_maps_drawn(0, 1) && ff7_lite_maps_drawn(1, 1) && !ff7_lite_maps_drawn(1, 0));
    CHECK(ff7_lite_maps_read(FF7_KNOB_OFF, 0) && ff7_lite_maps_read(FF7_KNOB_ALT, 0) && !ff7_lite_maps_read(FF7_KNOB_ON, 0));
    CHECK(ff7_lite_maps_read(FF7_KNOB_OFF, 1) && ff7_lite_maps_read(FF7_KNOB_ALT, 1) && ff7_lite_maps_read(FF7_KNOB_ON, 1));
    for (int r = 0; r < FF7_LITE_REASONS; r++) CHECK(ff7_lite_reason(r) && strlen(ff7_lite_reason(r)) > 3);
    CHECK(!strcmp(ff7_lite_reason(-1), "?") && !strcmp(ff7_lite_reason(FF7_LITE_REASONS), "?"));
}
/* The one threshold drops exactly the pixels FFNx.lighting.frag drops, for every 8-bit alpha, function and reference. */
static void test_alpha(void)
{
    static const float refs[] = { -0.1f, 0, 1.0f / 255, 0.25f, 0.5f, 127.0f / 255, 128.0f / 255, 0.999f, 1, 1.5f };
    for (int test = 0; test < 2; test++) for (int f = 0; f < 8; f++) for (size_t r = 0; r < sizeof refs / sizeof *refs; r++) {
        const float ref = refs[r];
        float drop = -7;
        if (!ff7_lite_alpha(1, test, f, ref, &drop)) { CHECK(test); continue; }
        for (int i = 0; i <= 255; i++) {
            const float t = (float)i / 255;
            int gone = t == 0;
            if (test) switch (f) {
                case FF7_LITE_NEVER: gone = 1; break;
                case FF7_LITE_LESS: gone |= !(t < ref); break;
                case FF7_LITE_EQUAL: gone |= !(t == ref); break;
                case FF7_LITE_LEQUAL: gone |= !(t <= ref); break;
                case FF7_LITE_GREATER: gone |= !(t > ref); break;
                case FF7_LITE_NOTEQUAL: gone |= !(t != ref); break;
                case FF7_LITE_GEQUAL: gone |= !(t >= ref); break;
            }
            CHECK((t <= drop) == gone);
        }
        CHECK(ff7_lite_alpha(0, test, f, ref, &drop) && drop == 0);   /* no texture: the white one, never dropped */
    }
}

/* ---- the uniforms: the lean shader's formula with them against FFNx's own formula with FFNx's uniforms ---- */
static double lin(double c) { const double l = c < 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); return l < 0 ? 0 : l > 1 ? 1 : l; }
static double sat(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static double dot3(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void unit3(double *v) { const double l = sqrt(dot3(v, v)); for (int i = 0; i < 3; i++) v[i] /= l; }
static void set3(double *o, const float *v) { for (int i = 0; i < 3; i++) o[i] = v[i]; }

/* FFNx.lighting.frag: calcLuminance + CalcConstIndirectLuminance, then the game's lights */
static void ffnx_pixel(const ff7_lite_frame_in *f, const ff7_lite_game_in *g, const double albedo[3], const double n[3], const double pos[3],
                       double shadow, double out[3])
{
    double L[3], V[3] = { -pos[0], -pos[1], -pos[2] }, H[3], F0[3], w[3] = { 0, 0, 0 };
    set3(L, f->light_dir);
    unit3(L);
    unit3(V);
    for (int i = 0; i < 3; i++) H[i] = V[i] + L[i];
    unit3(H);
    const double pr = f->material_data[0], rough = fmin(fmax(0.001, pr * pr), 1), metal = fmin(1, f->material_data[1]), spec = fmin(1, f->material_data[2]);
    for (int i = 0; i < 3; i++) F0[i] = spec * 0.08 * (1 - metal) + albedo[i] * metal;
    const double nl = sat(dot3(n, L)), nv = sat(dot3(n, V)) + 1e-5, vh = sat(dot3(V, H)), nh = fmax(dot3(n, H), 0), a2 = rough * rough;
    double den = nh * nh * (a2 - 1) + 1;
    den = 3.141592653589793 * den * den;
    const double k = (pr + 1) / 8, vis = 0.25 / ((nv * (1 - k) + k) * (nl * (1 - k) + k)), fc = pow(1 - vh, 5), f90 = sat(50 * F0[1]);
    for (int i = 0; i < 3; i++) {
        const double t = f->time_color[3] > 0 ? f->time_color[i] : 1;
        const double s = a2 / den * vis * (f90 * fc + (1 - fc) * F0[i]);
        out[i] = shadow * f->light_data[3] * lin(f->light_data[i]) * t * ((1 - metal) * 0.31831 * albedo[i] + s) * nl
               + f->ambient_data[3] * lin(f->ambient_data[i]) * t * 0.31831 * albedo[i];
    }
    for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) w[j] += n[i] * g->inv_view[4 * i + j];
    for (int i = 0; i < 3; i++) {
        double a = lin(g->global[i]);
        for (int q = 0; q < 3; q++) { double D[3]; set3(D, g->dir[q]); const double d = sat(dot3(w, D)); a += lin(g->color[q][i]) * d * d; }
        out[i] *= g->global[3] * lin(g->scripted[i]) * a;
    }
}
/* FFNx.lighting.lite.{frag,sh} */
static void lean_pixel(const ff7_lite_frame *f, const ff7_lite_game *g, const double albedo[3], const double n[3], const double pos[3],
                       double shadow, double out[3])
{
    double L[3], ga[3];
    set3(L, f->dir);
    const double ip = 1 / sqrt(dot3(pos, pos)), nlr = dot3(n, L), nvr = -dot3(n, pos) * ip, s = 1.000001 - dot3(pos, L) * ip;
    const double nl = sat(nlr), nh = fmax(nvr + nlr, 0), x = nh * nh * f->material[0] + 2 * s;
    const double vis = (sat(nvr) * f->material[3] + f->material[2]) * (nl * f->material[3] + f->material[2]);
    const double dg = nl * f->material[1] * s * s / (x * x * vis), fr = 1 - sqrt(fmin(0.5 * s, 1)), fc = fr * fr * fr * fr * fr;
    const double f90 = sat((albedo[1] * f->dir[3] + f->ambient[3]) * 50), u = dg - dg * fc;
    const double tx = (nl * f->light[3] + u * f->dir[3]) * shadow, ty = (u * f->ambient[3] + dg * fc * f90) * shadow;
    for (int i = 0; i < 3; i++) out[i] = albedo[i] * (f->light[i] * tx + f->ambient[i]) + f->light[i] * ty;
    set3(ga, g->ambient);
    for (int q = 0; q < 3; q++) { double D[3]; set3(D, g->dir[q]); const double d = sat(dot3(n, D)); for (int i = 0; i < 3; i++) ga[i] += g->color[q][i] * d * d; }
    for (int i = 0; i < 3; i++) out[i] *= ga[i];
}
static float rf(double lo, double hi) { return (float)(lo + (hi - lo) * rnd()); }
static void test_uniforms(void)
{
    double worst = 0;
    for (int c = 0; c < 400; c++) {
        ff7_lite_frame_in in = { { 1, 1, 1, 4 }, { 1, 1, 1, 1.5f }, { 0.7f, 0.5f, 0.1f, 0 }, { 0.3f, -1, -0.3f, 0 }, { 1, 1, 1, 0 }, { 0 }, 1024, 0.001f, 35 };
        ff7_lite_game_in g = { { 1, 1, 1, 1 }, { 1, 1, 1, 0 }, { { 0 } }, { { 0 } }, { 0 } };
        float v[16];
        camera(v, rnd() * 6.28, rnd() * 1.5);
        rigid_inverse(v, g.inv_view);
        if (c % 4) {
            for (int i = 0; i < 3; i++) {
                in.light_data[i] = rf(0, 1);
                in.ambient_data[i] = rf(0, 1);
                in.time_color[i] = rf(0, 1);
                g.global[i] = rf(0, 1);
                g.scripted[i] = rf(0, 1);
                for (int q = 0; q < 3; q++) { g.color[q][i] = rf(0, 1); g.dir[q][i] = rf(-0.6, 0.6); }
            }
            in.time_color[3] = (float)(c % 2);
            in.light_data[3] = rf(0.5, 6);
            in.material_data[0] = rf(0.2, 1.1);
            in.material_data[1] = rf(0, 1.2);
            in.material_data[2] = rf(0, 1.2);
            g.global[3] = 2.5f;
        }
        ff7_lite_frame f;
        ff7_lite_game e;
        ff7_lite_frame_values(&f, &in);
        ff7_lite_game_values(&e, &g);
        for (int k = 0; k < 200; k++) {
            double n[3] = { rnd() - 0.5, rnd() - 0.5, rnd() - 0.5 }, p[3] = { rnd() * 2e4 - 1e4, rnd() * 2e4 - 1e4, 100 + rnd() * 3e4 };
            double al[3] = { rnd(), rnd(), rnd() }, a[3], b[3];
            const double sh = rnd();
            unit3(n);
            ffnx_pixel(&in, &g, al, n, p, sh, a);
            lean_pixel(&f, &e, al, n, p, sh, b);
            for (int i = 0; i < 3; i++) worst = fmax(worst, fabs(a[i] - b[i]) / fmax(a[i], 0.02));
        }
    }
    CHECK(worst < 4e-3);   /* FFNx adds 1e-5 to one cosine; half an 8-bit step at most */
    printf("test_light: the lean formula with its uniforms is FFNx's within %.2g of the value (80,000 pixels)\n", worst);
    CHECK(ff7_light_linear(-1) == 0 && ff7_light_linear(2) == 1);
}
static void vm(const double p[4], const float m[16], double o[4])
{
    for (int j = 0; j < 4; j++) o[j] = p[0] * m[j] + p[1] * m[4 + j] + p[2] * m[8 + j] + p[3] * m[12 + j];
}
static void test_shadow_matrix(void)
{
    ff7_lite_frame_in in = { { 1, 1, 1, 4 }, { 1, 1, 1, 1 }, { 0.7f, 0.5f, 0.1f, 0 }, { 0, 0, 0, 0 }, { 1, 1, 1, 0 }, { 0 }, 1024, 0.001f, 35 };
    for (int i = 0; i < 16; i++) in.shadow_tex[i] = i % 4 == 3 ? (i == 15 ? 1 : 0) : rf(-1, 1);
    ff7_lite_frame f;
    ff7_lite_frame_values(&f, &in);
    for (int k = 0; k < 100; k++) {
        const double p[4] = { rnd() * 9 - 4, rnd() * 9 - 4, rnd() * 9 - 4, 1 };
        double t[4], s[4];
        vm(p, in.shadow_tex, t);
        vm(p, f.shadow_matrix, s);
        NEAR(s[0], t[0] * 1024 + 0.5, 1e-2);
        NEAR(s[1], t[1] * 1024 + 0.5, 1e-2);
        NEAR(s[2], t[2] - 0.001, 1e-5);
        NEAR(s[3], 1, 1e-6);
    }
    NEAR(f.shadow[0], 2.0 / 1024, 1e-9);
    NEAR(f.shadow[1], 1.0 / 1024, 1e-9);
    CHECK(f.shadow[2] == 35 && f.shadow[3] == 512);
    CHECK(f.dir[0] == 0 && f.dir[1] == 0 && f.dir[2] == 0);   /* no direction: no light, not a number that spreads */
}
static void test_field_values(void)
{
    float inv_tex[16], inv_view[16], v[16], fade[4], data[4];
    for (int i = 0; i < 16; i++) inv_tex[i] = i % 4 == 3 ? (i == 15 ? 1 : 0) : rf(-50, 50);
    camera(v, 1, 1);
    rigid_inverse(v, inv_view);
    const float fs[4] = { 0.3f, 1000, 100, 0 };
    ff7_lite_field_values(fade, data, inv_tex, inv_view, fs);
    for (int k = 0; k < 100; k++) {
        const double p[4] = { rnd(), rnd(), rnd(), 1 };   /* u, v, depth */
        double a[4], w[4];
        vm(p, inv_tex, a);
        vm(a, inv_view, w);
        NEAR(p[0] * fade[0] + p[1] * fade[1] + p[2] * fade[2] + fade[3], w[2], 1e-3);
    }
    NEAR(data[0], 0.7, 1e-6);
    NEAR(1050 * data[1] + data[2], 0.5, 1e-4);              /* half way through the fade */
    const float off[4] = { 0.3f, 1000, 100, 1 }, none[4] = { 0.3f, 1000, 0, 0 };
    ff7_lite_field_values(fade, data, inv_tex, inv_view, off);
    CHECK(data[1] == 0 && data[2] == 0);                    /* FF7_SHADOW_FADE=0: no height fades it */
    ff7_lite_field_values(fade, data, inv_tex, inv_view, none);
    CHECK(sat(999.0 * data[1] + data[2]) == 0 && sat(1001.0 * data[1] + data[2]) == 1);
}

/* ---- the lean set's shadow map ---- */
/* The world map's projection times viewport under an external mesh, as the headless game run gives it (16:9): the picture
 * is 28 degrees each side and 17 up and down. */
static const float MAP_CLIP[16] = { 0.5625f, 0, 0, 0,  0, -1, 0, 0,  0, 0, 0.29693f, 0.302959f,  0, 0, -151.8987f, 0 };
static const double PLAYER[3] = { 184496, 307, 123325 }, SUN[3] = { 0.433013, 0.866025, 0.25 };   /* towards the light, FFNx's default */
typedef struct { float view[16], player[3], to_light[3]; } cam;
static cam map_camera(const double at[3], double yaw, double down, double distance)
{
    cam c;
    const double r = 3.14159265358979 / 180;
    camera(c.view, yaw * r, down * r);
    for (int j = 0; j < 3; j++) {
        double t = j == 2 ? distance : 0, l = 0;
        for (int i = 0; i < 3; i++) { t -= at[i] * c.view[4 * i + j]; l += SUN[i] * c.view[4 * i + j]; }
        c.view[12 + j] = (float)t;
        c.player[j] = j == 2 ? (float)distance : 0;
        c.to_light[j] = (float)l;
    }
    return c;
}
static void to_view(const cam *c, const double w[3], double o[3])
{
    for (int j = 0; j < 3; j++) o[j] = w[0] * c->view[j] + w[1] * c->view[4 + j] + w[2] * c->view[8 + j] + c->view[12 + j];
}
static void in_light(const float m[16], const double v[3], double o[3])
{
    for (int j = 0; j < 3; j++) o[j] = v[0] * m[j] + v[1] * m[4 + j] + v[2] * m[8 + j] + m[12 + j];
}
static void light_of(const cam *c, float half, float size, float m[16], ff7_light_axes *a)
{
    float mid[3];
    ff7_light_axes_init(a, c->to_light, c->view, 1);
    ff7_lite_box_centre(mid, c->player, c->view, MAP_CLIP);
    ff7_light_view_matrix(m, a, mid, c->view, size > 0 ? 2 * half / size : 0);
}
static void test_axes(void)
{
    float first[3][3] = { { 0 } };
    for (int k = 0; k < 200; k++) {
        const cam c = map_camera(PLAYER, k * 7.3, 15 + k % 70, 10000);
        ff7_light_axes a;
        ff7_light_axes_init(&a, c.to_light, c.view, 1);
        const float *ax[3] = { a.right, a.up, a.fwd };
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) NEAR(ff7_light_dot(ax[i], ax[j]), i == j, 1e-5);
        NEAR(ff7_light_dot(a.fwd, c.to_light), -1, 1e-5);
        float x[3];
        ff7_light_cross(a.up, a.fwd, x);                     /* bx::mtxLookAt's handedness: right = up x forward */
        NEAR(ff7_light_dot(x, a.right), 1, 1e-5);
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {   /* the same world axes whatever the camera */
            const double w = ax[i][0] * c.view[4 * j] + ax[i][1] * c.view[4 * j + 1] + ax[i][2] * c.view[4 * j + 2];
            if (!k) first[i][j] = (float)w;
            NEAR(w, first[i][j], 1e-5);
        }
    }
    const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, above[3] = { 0, 1, 0 };
    ff7_light_axes a;
    ff7_light_axes_init(&a, above, id, 1);                   /* a light straight above has axes too */
    NEAR(ff7_light_dot(a.right, a.right), 1, 1e-5);
    NEAR(ff7_light_dot(a.up, a.up), 1, 1e-5);
}
/* Whole-texel steps: a point that stands still in the world keeps its place inside its texel while the player walks and
 * the camera turns and tilts; the box's middle is never more than half a texel off. */
static void test_snap(void)
{
    const double still[3] = { 186000, 250, 121000 };
    const float half = 12000, size = 1024, texel = 2 * half / size;
    double frac[2] = { 0, 0 }, moved = 0, last = 0;
    for (int k = 0; k < 2000; k++) {
        const double at[3] = { PLAYER[0] + 37.7 * k * 0.3, PLAYER[1] + 40 * sin(k * 0.1), PLAYER[2] - 11.3 * k * 0.3 };
        const cam c = map_camera(at, 0.9 * k, 45 + 20 * sin(k * 0.01), 10000);
        ff7_light_axes a;
        float m[16], mid[3];
        double v[3], l[3], mm[3];
        light_of(&c, half, size, m, &a);
        to_view(&c, still, v);
        in_light(m, v, l);
        for (int j = 0; j < 2; j++) {
            const double t = l[j] / texel, f = t - floor(t);
            if (!k) frac[j] = f;
            const double d = fabs(f - frac[j]);
            CHECK(fmin(d, 1 - d) < 0.01);
        }
        moved += fabs(l[0] - last) > texel * 0.5;
        last = l[0];
        ff7_lite_box_centre(mid, c.player, c.view, MAP_CLIP);
        set3(v, mid);
        in_light(m, v, mm);
        CHECK(fabs(mm[0]) <= texel * 0.501 && fabs(mm[1]) <= texel * 0.501 && fabs(mm[2]) < 0.1);
    }
    CHECK(moved > 100);                                      /* and it did move */
}
/* The share of the picture showing level ground that the box leaves without shadow, by brute force: bent and projected as
 * the vertex shader does. */
static double uncovered(const cam *c, float half)
{
    float m[16];
    ff7_light_axes a;
    light_of(c, half, 1024, m, &a);
    enum { N = 301 };
    static double u[N][N][3];
    double out = 0;
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) {
        const double w[3] = { PLAYER[0] + (i - N / 2) * 400.0, PLAYER[1], PLAYER[2] + (j - N / 2) * 400.0 }, R = 250000;
        double v[3], l[3];
        to_view(c, w, v);
        in_light(m, v, l);
        const double q = sqrt(v[0] * v[0] + v[2] * v[2]), e = R * exp(-v[1] / R), r = e * sin(q / R) / q;
        const double b[3] = { v[0] * r, R - e * cos(q / R), v[2] * r }, cw = b[2] * MAP_CLIP[11];
        u[i][j][0] = b[0] * MAP_CLIP[0] / cw;
        u[i][j][1] = b[1] * MAP_CLIP[5] / cw;
        u[i][j][2] = cw > 0 && fabs(u[i][j][0]) < 1 && fabs(u[i][j][1]) < 1 && (fabs(l[0]) > half || fabs(l[1]) > half);
    }
    for (int i = 0; i + 1 < N; i++) for (int j = 0; j + 1 < N; j++)
        if (u[i][j][2])
            out += fabs((u[i + 1][j][0] - u[i][j][0]) * (u[i][j + 1][1] - u[i][j][1]) - (u[i][j + 1][0] - u[i][j][0]) * (u[i + 1][j][1] - u[i][j][1]));
    return out / 4;
}
static int step_for(int step, const cam *c)
{
    ff7_light_axes a;
    ff7_light_axes_init(&a, c->to_light, c->view, 1);
    return ff7_lite_box_step(step, c->player, &a, c->view, MAP_CLIP);
}
static void test_box(void)
{
    float mid[3];
    cam c = map_camera(PLAYER, 33, 45, 10000);
    ff7_lite_box_centre(mid, c.player, c.view, MAP_CLIP);
    const float d[3] = { mid[0] - c.player[0], mid[1] - c.player[1], mid[2] - c.player[2] }, up[3] = { c.view[4], c.view[5], c.view[6] };
    NEAR(sqrtf(ff7_light_dot(d, d)), FF7_LITE_BOX_AHEAD, 0.1);
    NEAR(ff7_light_dot(d, up), 0, 0.1);                      /* over the ground ... */
    CHECK(d[2] > 0);                                         /* ... and away from the camera */
    c = map_camera(PLAYER, 0, 90, 10000);                    /* straight down: no heading */
    ff7_lite_box_centre(mid, c.player, c.view, MAP_CLIP);
    CHECK(isfinite(mid[0]) && isfinite(mid[1]) && isfinite(mid[2]));

    for (int yaw = 0; yaw < 360; yaw += 5) {                 /* the usual camera: the smallest box, and it covers the picture */
        c = map_camera(PLAYER, yaw, 45, 10000);
        CHECK(step_for(0, &c) == 0 && step_for(2, &c) == 0 && uncovered(&c, ff7_lite_box_half[0]) == 0);
        c = map_camera(PLAYER, yaw, 20, 10000);              /* looking far ahead: the largest */
        CHECK(step_for(0, &c) == 2 && step_for(2, &c) == 2);
        c = map_camera(PLAYER, yaw, 45, 35000);              /* zoomed out: the largest */
        CHECK(step_for(0, &c) == 2);
        c = map_camera(PLAYER, yaw, 80, 10000);
        CHECK(step_for(2, &c) == 0);
    }
    const double high[3] = { PLAYER[0], 6000, PLAYER[2] };   /* flying: the ground below shows more of itself */
    c = map_camera(high, 40, 45, 10000);
    CHECK(step_for(0, &c) == 2);

    double worst = 0;
    int step = 0, changes = 0;
    for (int down = 45; down >= 30; down--) for (int yaw = 0; yaw < 360; yaw += 15) {
        c = map_camera(PLAYER, yaw, down, 10000);
        const int next = step_for(step, &c);
        changes += next != step;
        step = next;
        worst = fmax(worst, uncovered(&c, ff7_lite_box_half[step]));
    }
    CHECK(worst < 0.015);                                    /* down to 30 degrees at most 1.5% of the picture, in its corners */
    CHECK(changes < 24);                                     /* in 16 full turns */
    printf("test_light: the light's box leaves at most %.2f%% of the picture without shadow (30 to 45 degrees down), %d changes in 16 turns\n",
           worst * 100, changes);
    for (int down = 20; down <= 60; down++) for (int yaw = 0; yaw < 360; yaw += 30) {   /* a camera that trembles does not change it back and forth */
        c = map_camera(PLAYER, yaw, down, 10000);
        step = step_for(step_for(0, &c), &c);
        for (int k = changes = 0; k < 20; k++) {
            c = map_camera(PLAYER, yaw + (k & 1) * 0.4, down + (k & 2) * 0.15, 10000 + (k % 3) * 20);
            const int next = step_for(step, &c);
            changes += next != step;
            step = next;
        }
        CHECK(changes <= 1);
    }
    CHECK(step_for(-3, &c) >= 0 && step_for(99, &c) < FF7_LITE_BOXES);
    float none[16] = { 0 };                                  /* before the first projection is set */
    ff7_light_axes a;
    ff7_light_axes_init(&a, c.to_light, c.view, 1);
    CHECK(ff7_lite_box_step(0, c.player, &a, c.view, none) == 0);
}
static void test_bias(void)
{
    ff7_lite_bias b = ff7_lite_bias_for(1, 1024);
    CHECK(b.texels == 1.5f && b.full_bias == 3);
    b = ff7_lite_bias_for(0, 1024);
    CHECK(b.texels == 0.75f && b.full_bias == 2);
    b = ff7_lite_bias_for(1, 4096);
    CHECK(b.texels == 1.5f && b.full_bias == 1.5f);          /* smaller texels need less */
}

int main(void)
{
    test_view_lights();
    test_axes();
    test_snap();
    test_box();
    test_bias();
    test_knob();
    test_alt();
    test_choice();
    test_alpha();
    test_uniforms();
    test_shadow_matrix();
    test_field_values();
    if (fails) { printf("test_light: %d failure(s)\n", fails); return 1; }
    printf("test_light: ok\n");
    return 0;
}
