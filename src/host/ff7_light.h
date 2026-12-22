/*
 * ff7_light.h - the CPU side of FFNx's lights (S1c Tasks 23 and 24). Pure arithmetic, header only; the drawing is FFNx's
 * (patches/ffnx/nx-0027: renderer.cpp). Tests: tests/nx/test_light.c.
 *
 * Matrices are FFNx's struct matrix: row vectors, p' = p M, sixteen floats row by row.
 */
#ifndef FF7_LIGHT_H
#define FF7_LIGHT_H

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
#endif
