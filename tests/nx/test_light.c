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

int main(void)
{
    test_view_lights();
    if (fails) { printf("test_light: %d failure(s)\n", fails); return 1; }
    printf("test_light: ok\n");
    return 0;
}
