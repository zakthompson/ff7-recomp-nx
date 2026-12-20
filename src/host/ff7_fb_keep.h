/*
 * ff7_fb_keep.h - framebuffer capture textures kept between uses (FF7_SWIRL_KEEP; S1c Task 10). Pure decisions, header
 * only; the bgfx calls are FFNx's (patches/ffnx/nx-0023, Renderer::createBlitTexture / blitTexture / deleteTexture).
 *
 * The battle swirl captures the screen into 4 textures at its start (the game's 0x4023F8: two halves of the screen,
 * twice each; FFNx's sub_673F5C -> make_framebuffer_tex -> create_framebuffer_texture -> Renderer::createBlitTexture)
 * and frees them at its end (0x40213B -> common_unload_texture -> Renderer::deleteTexture). Each create was a
 * framebuffer-sized bgfx texture with a zero-filled upload: about 80 ms of render thread time per battle on Switch 1.
 *
 * Kept: a texture freed by the game stays alive in a slot here, and the next capture of the same width, height and
 * format takes it again; a capture of another size or format (a dock change, HDR) takes an empty slot or replaces a
 * free slot of another size. At most FF7_FB_KEEP_N textures are kept; captures beyond that (all slots in use) are made
 * and destroyed as before. The capture's blit covers the texture except where the source lies outside the framebuffer;
 * those areas were black (the zero upload), so each capture into a kept texture clears them first: ff7_fb_pad_rects
 * gives the rectangles the blit does not cover. Not for any one game mode or mod: every framebuffer capture goes
 * through it.
 *
 * Handles are bgfx texture indices (uint16_t). Slots hold no pointers and need no destructor.
 */
#ifndef FF7_FB_KEEP_H
#define FF7_FB_KEEP_H
#include <stdint.h>

#define FF7_FB_KEEP_N 4

typedef struct {
    uint16_t handle;    /* the bgfx texture */
    uint16_t w, h;      /* its size in pixels */
    uint16_t fmt;       /* its bgfx::TextureFormat */
    uint8_t live;       /* the slot holds a texture */
    uint8_t used;       /* the game holds it (between its capture and its unload) */
    uint8_t pad;        /* its next blit clears the areas it does not cover (contents not black) */
} ff7_fb_keep_slot;

typedef struct {
    ff7_fb_keep_slot s[FF7_FB_KEEP_N];
} ff7_fb_keep_pool;

/* A free kept texture of this size and format, now taken (used, and its next blit clears its padding): its slot, or -1. */
static inline int ff7_fb_keep_take(ff7_fb_keep_pool *p, uint16_t w, uint16_t h, uint16_t fmt)
{
    for (int i = 0; i < FF7_FB_KEEP_N; i++) {
        ff7_fb_keep_slot *s = &p->s[i];
        if (s->live && !s->used && s->w == w && s->h == h && s->fmt == fmt) {
            s->used = 1;
            s->pad = 1;
            return i;
        }
    }
    return -1;
}

/* Where a new texture of this size will be kept: an empty slot, else a free slot of another size or format (its
 * texture is to be destroyed first: *evict = 1, *evict_handle its handle), else -1 (every slot in use: the new
 * texture is not kept). */
static inline int ff7_fb_keep_room(ff7_fb_keep_pool *p, int *evict, uint16_t *evict_handle)
{
    *evict = 0;
    for (int i = 0; i < FF7_FB_KEEP_N; i++)
        if (!p->s[i].live) return i;
    for (int i = 0; i < FF7_FB_KEEP_N; i++) {
        if (!p->s[i].used) {
            *evict = 1;
            *evict_handle = p->s[i].handle;
            p->s[i].live = 0;
            return i;
        }
    }
    return -1;
}

/* A new texture made for slot i (from ff7_fb_keep_room): used, and its first blit clears its padding (made without
 * contents). */
static inline void ff7_fb_keep_put(ff7_fb_keep_pool *p, int i, uint16_t handle, uint16_t w, uint16_t h, uint16_t fmt)
{
    ff7_fb_keep_slot *s = &p->s[i];
    s->handle = handle;
    s->w = w;
    s->h = h;
    s->fmt = fmt;
    s->live = 1;
    s->used = 1;
    s->pad = 1;
}

/* The game frees a texture: 1 when it is a kept one (now free; not to be destroyed), 0 when it is not kept (destroy it
 * as before). A kept texture freed twice stays free (1 again). */
static inline int ff7_fb_keep_release(ff7_fb_keep_pool *p, uint16_t handle)
{
    for (int i = 0; i < FF7_FB_KEEP_N; i++) {
        ff7_fb_keep_slot *s = &p->s[i];
        if (s->live && s->handle == handle) {
            s->used = 0;
            s->pad = 0;
            return 1;
        }
    }
    return 0;
}

/* The blit into this texture: 1 when it must clear the areas it does not cover first (a kept texture's first blit
 * since its capture; then 0 until the next capture), with the texture's size and format; 0 otherwise. */
static inline int ff7_fb_keep_pad_due(ff7_fb_keep_pool *p, uint16_t handle, uint16_t *w, uint16_t *h, uint16_t *fmt)
{
    for (int i = 0; i < FF7_FB_KEEP_N; i++) {
        ff7_fb_keep_slot *s = &p->s[i];
        if (s->live && s->used && s->handle == handle && s->pad) {
            s->pad = 0;
            *w = s->w;
            *h = s->h;
            *fmt = s->fmt;
            return 1;
        }
    }
    return 0;
}

/* Empties the free slots (a resize, the renderer's shutdown): their handles into out (room for FF7_FB_KEEP_N), to be
 * destroyed; returns how many. With forget_used, the slots the game still holds are emptied too, their textures left
 * to the game's own unload (destroyed then, as any texture that is not kept). */
static inline int ff7_fb_keep_drop(ff7_fb_keep_pool *p, int forget_used, uint16_t *out)
{
    int n = 0;
    for (int i = 0; i < FF7_FB_KEEP_N; i++) {
        ff7_fb_keep_slot *s = &p->s[i];
        if (!s->live) continue;
        if (!s->used) {
            out[n++] = s->handle;
            s->live = 0;
        } else if (forget_used) {
            s->live = 0;
        }
    }
    return n;
}

/* ---- The areas of a capture texture its blit does not cover ----
 * The blit (Renderer::blitTexture) writes copy_w x copy_h pixels at (0, dst_y) of the w x h texture when it copies
 * (copies != 0); the rest must read black. Up to 3 rectangles: the rows above dst_y, the rows below the copy, and the
 * columns right of it beside the copy. Nothing copied: the whole texture. Returns how many. */
typedef struct { uint16_t x, y, w, h; } ff7_fb_rect;

static inline void ff7_fb_rect_set(ff7_fb_rect *r, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    r->x = x;
    r->y = y;
    r->w = w;
    r->h = h;
}

static inline int ff7_fb_pad_rects(uint16_t w, uint16_t h, int copies, uint16_t dst_y, uint16_t copy_w, uint16_t copy_h,
                                   ff7_fb_rect out[3])
{
    if (!w || !h) return 0;
    if (!copies || !copy_w || !copy_h || dst_y >= h) {
        ff7_fb_rect_set(&out[0], 0, 0, w, h);
        return 1;
    }
    if (copy_w > w) copy_w = w;
    if (copy_h > h - dst_y) copy_h = (uint16_t)(h - dst_y);
    int n = 0;
    if (dst_y) ff7_fb_rect_set(&out[n++], 0, 0, w, dst_y);
    const uint16_t end = (uint16_t)(dst_y + copy_h);
    if (end < h) ff7_fb_rect_set(&out[n++], 0, end, w, (uint16_t)(h - end));
    if (copy_w < w) ff7_fb_rect_set(&out[n++], copy_w, dst_y, (uint16_t)(w - copy_w), copy_h);
    return n;
}

/* FF7_SWIRL_KEEP's text: 1 kept (unset or empty: the default), 0 stock (made and destroyed with each capture), -1
 * not understood (the default then, logged). */
static inline int ff7_fb_keep_parse(const char *e)
{
    if (!e || !*e) return 1;
    while (*e == ' ' || *e == '\t') e++;
    const char c = *e;
    if (c != '0' && c != '1') return -1;
    e++;
    while (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n') e++;
    return *e ? -1 : c - '0';
}

#endif
