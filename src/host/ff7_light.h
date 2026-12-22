/*
 * ff7_light.h - the CPU side of FFNx's lights (S1c Tasks 23 and 24). Pure arithmetic, header only; the drawing is FFNx's
 * (patches/ffnx/nx-0027, nx-0028: renderer.cpp, lighting.cpp). Tests: tests/nx/test_light.c.
 *
 * Matrices are FFNx's struct matrix: row vectors, p' = p M, sixteen floats row by row.
 *
 * Contents: the world map's model lights (ff7_light_view_dir); then the lean lit program (FF7_LIGHT_LEAN,
 * misc/FFNx.lighting.lite.*): its knob, which draws it takes, its uniforms; then its shadows: the light's box on the world
 * map, whole-texel steps with axes fixed to the world, the bias and the offset along the normal.
 */
#ifndef FF7_LIGHT_H
#define FF7_LIGHT_H
#include <math.h>
#include <stdint.h>
#include <string.h>

/*
 * The world map's model lights under an external world mesh (Advanced lighting off). FFNx's shader turns a model's normal
 * back with the inverse of the view matrix before it meets the light (worldNormal = invViewMatrix * normal). On the stock
 * map the view matrix is the identity, so the game's directions are the picture's own axes: from above, whatever the
 * camera's heading. An external mesh has a real view matrix (update_view_matrix), with the world's y axis pointing up
 * where the picture's points down: the same directions then light a model from below. `out` is the direction that gives
 * the stock map's light under `view`: n (view^-1) . out = n . dir for every view-space normal n (view a rotation).
 */
static inline void ff7_light_view_dir(const float view[16], const float dir[3], float out[3])
{
    for (int i = 0; i < 3; i++) out[i] = view[4 * i] * dir[0] + view[4 * i + 1] * dir[1] + view[4 * i + 2] * dir[2];
}

/* ---- FF7_LIGHT_LEAN ---- */
/* The lean set: the lean programs with their own shadow map (size, 16-bit depth, box, bias). FFNx's set: FFNx's programs
 * and shadow map. FF7_LITE_ALT (test builds): both, in turns of FF7_LITE_ALT_MS of play, named on the screen. */
enum { FF7_LITE_OFF = 0, FF7_LITE_ON = 1, FF7_LITE_ALT = 2 };
#define FF7_LITE_ALT_MS 10000

/* Unset or empty: `def`; "0", "1", "alt"; anything else: `def`, *bad set. */
static inline int ff7_lite_knob(const char *e, int def, int *bad)
{
    *bad = 0;
    if (!e || !*e) return def;
    if (!strcmp(e, "0")) return FF7_LITE_OFF;
    if (!strcmp(e, "1")) return FF7_LITE_ON;
    if (!strcmp(e, "alt")) return FF7_LITE_ALT;
    *bad = 1;
    return def;
}

/* Play time: the time since the frame before, of frames with a lit draw only. A long frame (a load, a held game) counts as
 * FF7_LITE_ALT_FRAME_MS at most. Returns 1 when the set in use changes after this frame. */
#define FF7_LITE_ALT_FRAME_MS 100
typedef struct { uint32_t ms; int lean; } ff7_lite_alt;
static inline int ff7_lite_alt_frame(ff7_lite_alt *a, uint32_t frame_ms, int lit)
{
    if (!lit) return 0;
    a->ms += frame_ms < FF7_LITE_ALT_FRAME_MS ? frame_ms : FF7_LITE_ALT_FRAME_MS;
    if (a->ms < FF7_LITE_ALT_MS) return 0;
    a->ms = 0;
    a->lean = !a->lean;
    return 1;
}

/* ---- which draws the lean program takes ---- */
/* RendererAlphaFunc (renderer.h) */
enum { FF7_LITE_NEVER, FF7_LITE_LESS, FF7_LITE_EQUAL, FF7_LITE_LEQUAL, FF7_LITE_GREATER, FF7_LITE_NOTEQUAL, FF7_LITE_GEQUAL, FF7_LITE_ALWAYS };
/* The lean pixel shader drops a pixel whose texture alpha is at or below one threshold, *drop. That covers FFNx's "alpha
 * 0 is dropped" with no test, with GREATER, GEQUAL and ALWAYS, and with NOTEQUAL 0. Returns 0 for a test it cannot do. */
static inline int ff7_lite_alpha(int textured, int test, int func, float ref, float *drop)
{
    *drop = 0;
    if (!textured || !test) return 1;
    switch (func) {
    case FF7_LITE_GREATER: *drop = ref > 0 ? ref : 0; return 1;
    case FF7_LITE_GEQUAL: *drop = ref > 0 ? nextafterf(ref, -1.0f) : 0; return 1;
    case FF7_LITE_ALWAYS: return 1;
    case FF7_LITE_NOTEQUAL: return ref == 0;
    default: return 0;
    }
}

typedef struct {
    int tl;                   /* vertices already on the screen (2D) */
    int fb_texture;           /* a texture of the picture so far */
    int normal_map, pbr_map;  /* bound */
    int ibl;                  /* image based lighting's textures there and on */
    int debug;                /* the lighting tool's debug output */
    int facial;               /* the fields' face textures (PSX style) */
    int kawai;                /* a colour offset after the light */
    int per_pixel;            /* the game's lights per pixel (always, with Advanced lighting) */
    int textured, alpha_test, alpha_func;
    float alpha_ref;
} ff7_lite_ask;

/* Why a lit draw needs FFNx's full program; FF7_LITE_TAKES: the lean one draws it the same. */
enum {
    FF7_LITE_TAKES = 0, FF7_LITE_2D, FF7_LITE_FB_TEXTURE, FF7_LITE_DEBUG, FF7_LITE_FACIAL, FF7_LITE_KAWAI, FF7_LITE_GAME_LIGHTS, FF7_LITE_ALPHA_TEST,
    FF7_LITE_NO_PROGRAM, FF7_LITE_WALKMESH, FF7_LITE_REASONS
};
static inline int ff7_lite_why_full(const ff7_lite_ask *a)
{
    float drop;
    if (a->tl) return FF7_LITE_2D;
    if (a->fb_texture) return FF7_LITE_FB_TEXTURE;
    if (a->debug) return FF7_LITE_DEBUG;
    if (a->facial) return FF7_LITE_FACIAL;
    if (a->kawai) return FF7_LITE_KAWAI;
    if (!a->per_pixel) return FF7_LITE_GAME_LIGHTS;
    if (!ff7_lite_alpha(a->textured, a->alpha_test, a->alpha_func, a->alpha_ref, &drop)) return FF7_LITE_ALPHA_TEST;
    return FF7_LITE_TAKES;
}
static inline const char *ff7_lite_reason(int why)
{
    static const char *const text[FF7_LITE_REASONS] = {
        "none", "2D vertices", "a texture taken from the picture", "the lighting tool's debug output", "a face drawn the PSX's way", "a colour offset after the light",
        "the game's lights not per pixel", "an alpha test other than greater, greater or equal, not equal 0 or always",
        "its lean program is missing", "the walkmesh shown for debugging" };
    return why >= 0 && why < FF7_LITE_REASONS ? text[why] : "?";
}

/* Maps the lean set leaves out: a draw with them goes through the lean program without them, not through the full one, so
 * that a mod which brings them costs no more than one which does not. Without a normal map the mesh's own normals stand,
 * without a PBR map the lighting table's material (roughness 0.7, metallic 0.5, specular 0.1), without image based
 * lighting the table's flat ambient light: what FFNx draws for a model that has no such map. */
enum { FF7_LITE_MAP_NORMAL, FF7_LITE_MAP_PBR, FF7_LITE_MAP_IBL, FF7_LITE_MAPS };
/* One bit (1 << FF7_LITE_MAP_...) per map this draw has and the lean set leaves out. */
static inline int ff7_lite_left_out(const ff7_lite_ask *a)
{
    return (a->normal_map ? 1 << FF7_LITE_MAP_NORMAL : 0) | (a->pbr_map ? 1 << FF7_LITE_MAP_PBR : 0) | (a->ibl ? 1 << FF7_LITE_MAP_IBL : 0);
}
static inline const char *ff7_lite_map_name(int map)
{
    static const char *const text[FF7_LITE_MAPS] = { "normal maps", "PBR maps", "image based lighting" };
    return map >= 0 && map < FF7_LITE_MAPS ? text[map] : "?";
}
/* Are the maps drawn with now? Not while the lean set is in use (lean), in its few draws through FFNx's program neither
 * (a face lit by them would not match its head); but a mod's own lighting shaders get them. */
static inline int ff7_lite_maps_drawn(int lean, int mod_shader) { return !lean || mod_shader; }
/* Are their files worth reading? Not when no turn of the run (FF7_LITE_OFF, _ON, _ALT) draws with them. */
static inline int ff7_lite_maps_read(int knob, int mod_shader) { return ff7_lite_maps_drawn(knob == FF7_LITE_ON, mod_shader); }

/* ---- the uniforms (misc/FFNx.lighting.lite.sh names them) ---- */
/* FFNx.common.sh's toLinear: sRGB to linear, clamped to 0..1 */
static inline float ff7_light_linear(float c)
{
    const float l = c < 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
    return l < 0 ? 0 : l > 1 ? 1 : l;
}
#define FF7_LITE_INV_PI 0.31831f   /* FFNx.lighting.sh's */

/* What is the same for every draw of a frame. */
typedef struct {
    float light_data[4], ambient_data[4], material_data[4], light_dir[4];   /* LightingState's */
    float time_color[4];               /* rgb; w: 1 when the time of day colours the light */
    float shadow_tex[16];              /* lightViewProjTexMatrix */
    float size, bias, normal_offset;   /* the shadow map's side in texels; depth 0..1; units */
} ff7_lite_frame_in;
typedef struct {
    float light[4], ambient[4], material[4], dir[4], shadow[4], shadow_matrix[16];
} ff7_lite_frame;
static inline float ff7_lite_min1(float v) { return v < 1 ? v : 1; }
static inline void ff7_lite_frame_values(ff7_lite_frame *o, const ff7_lite_frame_in *in)
{
    const float rough = in->material_data[0], metal = ff7_lite_min1(in->material_data[1]), spec = ff7_lite_min1(in->material_data[2]);
    const float r2 = rough * rough, r = ff7_lite_min1(r2 > 0.001f ? r2 : 0.001f), a2 = r * r, k = (rough + 1.0f) / 8.0f;
    const float *d = in->light_dir;
    const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int i = 0; i < 3; i++) {
        const float time = in->time_color[3] > 0 ? in->time_color[i] : 1.0f;
        o->light[i] = ff7_light_linear(in->light_data[i]) * in->light_data[3] * time;
        o->ambient[i] = ff7_light_linear(in->ambient_data[i]) * in->ambient_data[3] * time * FF7_LITE_INV_PI;
        o->dir[i] = len > 0 ? d[i] / len : 0;
    }
    o->light[3] = (1.0f - metal) * FF7_LITE_INV_PI;
    o->ambient[3] = (1.0f - metal) * spec * 0.08f;
    o->material[0] = a2 - 1.0f;
    o->material[1] = a2 / 3.1415926535f;
    o->material[2] = k;
    o->material[3] = 1.0f - k;
    o->dir[3] = metal;
    o->shadow[0] = 2.0f / in->size;
    o->shadow[1] = 1.0f / in->size;
    o->shadow[2] = in->normal_offset;
    o->shadow[3] = in->size * 0.5f;
    /* texels + 0.5 across, depth less the bias (the shadow matrix is affine: its w column is 0 0 0 1) */
    for (int i = 0; i < 4; i++) {
        o->shadow_matrix[4 * i] = in->shadow_tex[4 * i] * in->size + 0.5f * in->shadow_tex[4 * i + 3];
        o->shadow_matrix[4 * i + 1] = in->shadow_tex[4 * i + 1] * in->size + 0.5f * in->shadow_tex[4 * i + 3];
        o->shadow_matrix[4 * i + 2] = in->shadow_tex[4 * i + 2] - in->bias * in->shadow_tex[4 * i + 3];
        o->shadow_matrix[4 * i + 3] = in->shadow_tex[4 * i + 3];
    }
}

/* What changes from draw to draw: the game's lights (setGameLightData) in view space, as linear light. */
typedef struct {
    float global[4], scripted[4], color[3][4], dir[3][4];
    float inv_view[16];
} ff7_lite_game_in;
typedef struct { float ambient[4], color[3][4], dir[3][4]; } ff7_lite_game;
static inline void ff7_lite_game_values(ff7_lite_game *o, const ff7_lite_game_in *in)
{
    memset(o, 0, sizeof *o);
    for (int i = 0; i < 3; i++) {
        const float s = in->global[3] * ff7_light_linear(in->scripted[i]);
        o->ambient[i] = s * ff7_light_linear(in->global[i]);
        for (int n = 0; n < 3; n++) {
            o->color[n][i] = s * ff7_light_linear(in->color[n][i]);
            /* the shader's dot(invViewMatrix * normal, dir) = dot(normal, this) */
            o->dir[n][i] = in->inv_view[4 * i] * in->dir[n][0] + in->inv_view[4 * i + 1] * in->dir[n][1] + in->inv_view[4 * i + 2] * in->dir[n][2];
        }
    }
}

/* The field shadow's fade between floors: world height at a shadow map point is x u + y v + z depth + w, and the data
 * 1 - occlusion, 1 / range, -start / range. fieldShadowData.w > 0.5 leaves the fade out (FF7_SHADOW_FADE=0). */
static inline void ff7_lite_field_values(float fade[4], float data[4], const float inv_shadow_tex[16], const float inv_view[16],
                                         const float field_shadow_data[4])
{
    for (int i = 0; i < 4; i++) {
        fade[i] = 0;
        for (int k = 0; k < 4; k++) fade[i] += inv_shadow_tex[4 * i + k] * inv_view[4 * k + 2];
    }
    const float range = field_shadow_data[2] > 0.001f ? field_shadow_data[2] : 0.001f;
    const int off = field_shadow_data[3] > 0.5f;
    data[0] = 1.0f - field_shadow_data[0];
    data[1] = off ? 0 : 1.0f / range;
    data[2] = off ? 0 : -field_shadow_data[1] / range;
    data[3] = 0;
}

/* ---- the lean set's shadow map ---- */
#define FF7_LITE_MAP_SIZE 1024             /* unless the player chose a size ("Shadow detail") */
/* FFNx's own bias (40 units on the world map and in battles, 6 in fields) is too little for texels four times as large: the
 * ground shadows itself. The lean programs move the shadow lookup along the normal by `texels`; FFNx's programs cannot, so
 * their bias on this map is `full_bias` times FFNx's at 1024 (less at a larger size). Against a 16384 map, on recorded
 * frames: the slopes of the world map need 1.5 texels; in battles that lets light onto thin limbs, and 0.5 to 1 is best. */
typedef struct { float texels, full_bias; } ff7_lite_bias;
static inline ff7_lite_bias ff7_lite_bias_for(int world_mesh, int map_size)
{
    const float larger = map_size > FF7_LITE_MAP_SIZE ? (float)FF7_LITE_MAP_SIZE / (float)map_size : 1.0f;
    const ff7_lite_bias b = { world_mesh ? 1.5f : 0.75f, 1.0f + (world_mesh ? 2.0f : 1.0f) * larger };
    return b;
}
/* The light's box on a world map with an external mesh: half its side, and how far ahead of the player its middle is. */
#define FF7_LITE_BOXES 3
static const float ff7_lite_box_half[FF7_LITE_BOXES] = { 12000.0f, 16000.0f, 20000.0f };
#define FF7_LITE_BOX_AHEAD 2500.0f
#define FF7_LITE_BEND_RADIUS 250000.0f     /* FFNx.common.sh's ApplySphericalWorld */

/* A chosen size, or `def` for none; within what FFNx allows. */
static inline int ff7_lite_map_size(int chosen, int def) { return chosen <= 0 ? def : chosen > 16384 ? 16384 : chosen < 256 ? 256 : chosen; }

static inline float ff7_light_dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void ff7_light_cross(const float a[3], const float b[3], float o[3])
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
static inline float ff7_light_unit(float v[3])
{
    const float l = sqrtf(ff7_light_dot(v, v));
    if (l > 0) for (int i = 0; i < 3; i++) v[i] /= l;
    return l;
}

/* The light's camera axes in view space, as bx::mtxLookAt makes them: forward (away from the light), right, up. */
typedef struct { float right[3], up[3], fwd[3]; } ff7_light_axes;
/* to_light: towards the light, view space. vertical: 1 or 2, the world axis that points up or down (y; z in fields).
 * With the up vector fixed to the world, turning the camera does not turn the shadow map under the shadows. */
static inline void ff7_light_axes_init(ff7_light_axes *a, const float to_light[3], const float view[16], int vertical)
{
    for (int i = 0; i < 3; i++) a->fwd[i] = -to_light[i];
    ff7_light_unit(a->fwd);
    float up[3] = { view[4 * vertical], view[4 * vertical + 1], view[4 * vertical + 2] };
    ff7_light_unit(up);
    if (fabsf(ff7_light_dot(up, a->fwd)) > 0.999f)   /* a light straight above: any other world axis */
        for (int i = 0; i < 3; i++) up[i] = view[i];
    ff7_light_cross(up, a->fwd, a->right);
    ff7_light_unit(a->right);
    ff7_light_cross(a->fwd, a->right, a->up);
}
/* The light's view matrix (from view space) with `centre` in the middle, moved by less than half a texel so that the
 * world's origin falls on a corner of a texel: a box that moves with the player or the scene then moves in whole texels,
 * and a shadow edge on standing ground does not crawl. texel: in units; 0: not moved. */
static inline void ff7_light_view_matrix(float m[16], const ff7_light_axes *a, const float centre[3], const float view[16], float texel)
{
    for (int i = 0; i < 3; i++) {
        m[4 * i] = a->right[i];
        m[4 * i + 1] = a->up[i];
        m[4 * i + 2] = a->fwd[i];
        m[4 * i + 3] = 0;
    }
    const float *axis[3] = { a->right, a->up, a->fwd };
    for (int j = 0; j < 3; j++) {
        double t = 0, origin = 0;
        for (int i = 0; i < 3; i++) {
            t -= (double)centre[i] * axis[j][i];
            origin += (double)view[12 + i] * axis[j][i];
        }
        if (texel > 0 && j < 2) t -= (origin + t) - floor((origin + t) / texel + 0.5) * texel;
        m[12 + j] = (float)t;
    }
    m[15] = 1;
}

/* The middle of the box: ahead of the player (view space) along the camera's heading over the ground. clip: the
 * projection times the viewport (what a view-space point is multiplied with); its w says which way the camera looks. */
static inline void ff7_lite_box_centre(float out[3], const float player[3], const float view[16], const float clip[16])
{
    const float side = clip[11] < 0 ? -1.0f : 1.0f;
    float up[3] = { view[4], view[5], view[6] };
    ff7_light_unit(up);
    float h[3] = { -up[2] * side * up[0], -up[2] * side * up[1], side - up[2] * side * up[2] };   /* forward, without its vertical part */
    const float l = ff7_light_unit(h);
    for (int i = 0; i < 3; i++) out[i] = player[i] + (l > 0.001f ? FF7_LITE_BOX_AHEAD * h[i] : 0);
}

/* Is any ground on the edge of a box of this half side in the picture? Ground: the level planes through the player and
 * through the world's height 0 (the player may fly), bent as the vertex shaders bend it. The ground in the picture is one
 * piece around the middle of the box, so it reaches out of the box only where it crosses the edge. margin: 1 is the
 * whole picture, less leaves out its border. */
#define FF7_LITE_EDGE_STEPS 10
static inline int ff7_lite_box_edge_seen(float half, const float centre[3], const float player[3], const ff7_light_axes *a,
                                         const float view[16], const float clip[16], float margin)
{
    float up[3] = { view[4], view[5], view[6] };
    ff7_light_unit(up);
    const float slope = ff7_light_dot(a->fwd, up);
    if (fabsf(slope) < 0.05f) return 1;              /* a light along the ground: the largest box */
    const float origin[3] = { player[0] - view[12], player[1] - view[13], player[2] - view[14] };
    const float drop[2] = { 0, -ff7_light_dot(origin, up) };   /* from the player to height 0 */
    for (int g = 0; g < 2; g++) {
        const float level = ff7_light_dot(player, up) + drop[g];
        for (int i = 0; i < 4 * FF7_LITE_EDGE_STEPS; i++) {
            const float along = -half + 2.0f * half * (float)(i % FF7_LITE_EDGE_STEPS) / FF7_LITE_EDGE_STEPS;
            const int s = i / FF7_LITE_EDGE_STEPS;
            const float x = s == 0 ? along : s == 1 ? half : s == 2 ? -along : -half;
            const float y = s == 0 ? -half : s == 1 ? along : s == 2 ? half : -along;
            float p[3];
            for (int k = 0; k < 3; k++) p[k] = centre[k] + x * a->right[k] + y * a->up[k];
            const float t = (level - ff7_light_dot(p, up)) / slope;
            for (int k = 0; k < 3; k++) p[k] += t * a->fwd[k];
            const float q = sqrtf(p[0] * p[0] + p[2] * p[2]), ang = q / FF7_LITE_BEND_RADIUS, e = FF7_LITE_BEND_RADIUS * expf(-p[1] / FF7_LITE_BEND_RADIUS);
            const float reach = q > 0 ? e * sinf(ang) / q : 0;
            p[0] *= reach;
            p[1] = FF7_LITE_BEND_RADIUS - e * cosf(ang);
            p[2] *= reach;
            const float w = p[0] * clip[3] + p[1] * clip[7] + p[2] * clip[11] + clip[15];
            const float cx = p[0] * clip[0] + p[1] * clip[4] + p[2] * clip[8] + clip[12];
            const float cy = p[0] * clip[1] + p[1] * clip[5] + p[2] * clip[9] + clip[13];
            if (w > 0 && fabsf(cx) < margin * w && fabsf(cy) < margin * w) return 1;
        }
    }
    return 0;
}
/* The box for this frame from the one before (an index in ff7_lite_box_half): larger as soon as its edge shows inside
 * the picture, smaller only when the smaller one's edge would be clear of it, so that a camera near the limit does not
 * change it back and forth (each change moves every shadow edge once). */
#define FF7_LITE_GROW_MARGIN 0.90f
#define FF7_LITE_SHRINK_MARGIN 0.98f
static inline int ff7_lite_box_step(int step, const float player[3], const ff7_light_axes *a, const float view[16], const float clip[16])
{
    float centre[3];
    ff7_lite_box_centre(centre, player, view, clip);
    if (step < 0 || step >= FF7_LITE_BOXES) step = 0;
    if (step + 1 < FF7_LITE_BOXES && ff7_lite_box_edge_seen(ff7_lite_box_half[step], centre, player, a, view, clip, FF7_LITE_GROW_MARGIN)) {
        do step++;
        while (step + 1 < FF7_LITE_BOXES && ff7_lite_box_edge_seen(ff7_lite_box_half[step], centre, player, a, view, clip, FF7_LITE_GROW_MARGIN));
        return step;
    }
    while (step > 0 && !ff7_lite_box_edge_seen(ff7_lite_box_half[step - 1], centre, player, a, view, clip, FF7_LITE_SHRINK_MARGIN)) step--;
    return step;
}
#endif
