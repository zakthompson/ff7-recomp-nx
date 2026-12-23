/*
 * ff7_tex_keep.h - mod replacement textures kept on the GPU after the game frees them (FF7_TEXKEEP_MB; S1c Task 11).
 * Pure decisions, header only; the bgfx calls are FFNx's (patches/ffnx/nx-0024: ff7r_tex_keep_load in renderer.cpp,
 * which saveload.cpp's mod texture loaders call, and Renderer::deleteTexture / destroyAll / the frame).
 *
 * The game frees its texture sets at a mode change (a battle's end, the post-battle menu, a field) and loads them again
 * right after; with a texture mod each load opens the mod's file again (FFNx load_normal_texture / load_animated_texture
 * -> load_texture_helper -> Renderer::createTextureHandle: the mapping, the open, the read, the parse, then the upload
 * on the render thread). Echo-S's menu and font pages cost 80-117 ms at every battle end and field return on Switch 1
 * (.superpowers/sdd/s1c/analysis-q-s1c-2.md section 1.6).
 *
 * Kept: a texture made from a file stays alive when the game frees it (free), and the next load of the very same file
 * takes it again (held) instead of opening it. The key is the whole request: how it was decoded (libpng or bimg), sRGB
 * or not, the path asked for, and what that path opens right now (which mod and which of its files, or the game
 * folder's own file: a mod's Conditional folder can change that during the run). A key must match byte for byte; a
 * texture is never given to two holders at once (a second load of a file still held makes its own). Only free
 * textures cost memory beyond stock: their bytes are kept under the budget, the least recently freed destroyed first,
 * never one freed during the current frame (the same unload can free one texture twice: a mod's stand-in for palettes
 * it has no image for sits in several of a set's slots). A texture bigger than the budget is not kept.
 *
 * Handles are bgfx texture indices (uint16_t). The table holds no pointers and needs no destructor.
 */
#ifndef FF7_TEX_KEEP_H
#define FF7_TEX_KEEP_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FF7_TEX_KEEP_N 1024       /* textures tracked at once (held and free); more are made and destroyed as stock */
#define FF7_TEX_KEEP_KEY 320      /* a key's room, its NUL included; a longer one is not kept */
#define FF7_TEX_KEEP_DEFAULT_MB 64
#define FF7_TEX_KEEP_MAX_MB 2048

typedef struct {
    uint64_t bytes;          /* its size (all mips) */
    uint64_t hash;           /* FNV-1a of key: a quick first test; the key itself decides */
    uint32_t freed_at;       /* the release count when it was last freed: least recently freed first */
    uint32_t freed_frame;    /* the frame it was freed in: not destroyed before the next one */
    uint32_t w, h;           /* what the load reported */
    uint16_t handle;         /* the bgfx texture */
    uint8_t live;            /* the entry holds a texture */
    uint8_t used;            /* the game holds it (between its load and its free) */
    char key[FF7_TEX_KEEP_KEY];
} ff7_tex_keep_entry;

typedef struct {
    uint64_t budget;         /* bytes of free textures kept at most; 0: nothing is kept (off, or shut down) */
    uint64_t free_bytes;     /* bytes of the free textures kept now */
    uint32_t clock;          /* releases so far (LRU order) */
    uint32_t frame;          /* frames so far */
    /* counters since the start (for the lines that say them) */
    uint32_t hits, puts, evicted, too_big, full, stale;
    uint64_t hit_bytes, evicted_bytes;
    ff7_tex_keep_entry e[FF7_TEX_KEEP_N];
} ff7_tex_keep;

static inline uint64_t ff7_tex_keep_hash(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) {
        h ^= (uint8_t)*s;
        h *= 1099511628211ull;
    }
    return h;
}

/* The key of a texture load: png (1: libpng, 0: bimg), srgb, the path asked for, and what it opens now (source: "game",
 * or a mod's identity). The path's length goes first, so no path and source pair can spell another's. 1, or 0 when it
 * does not fit in n (not kept then). */
static inline int ff7_tex_keep_make_key(char *out, size_t n, int png, int srgb, const char *path, const char *source)
{
    const int w = snprintf(out, n, "%c%c%zu:%s|%s", png ? 'p' : 'b', srgb ? 's' : 'l', strlen(path), path, source);
    return w > 0 && (size_t)w < n;
}

/* A free texture with exactly this key, now held again: its entry (w, h as its load reported), or -1. */
static inline int ff7_tex_keep_take(ff7_tex_keep *p, const char *key, uint32_t *w, uint32_t *h)
{
    if (!p->budget) return -1;
    const uint64_t hash = ff7_tex_keep_hash(key);
    for (int i = 0; i < FF7_TEX_KEEP_N; i++) {
        ff7_tex_keep_entry *e = &p->e[i];
        if (!e->live || e->used || e->hash != hash || strcmp(e->key, key)) continue;
        e->used = 1;
        p->free_bytes -= e->bytes;
        p->hits++;
        p->hit_bytes += e->bytes;
        *w = e->w;
        *h = e->h;
        return i;
    }
    return -1;
}

/* The least recently freed free texture that may be destroyed now (freed before this frame): its entry, or -1. */
static inline int ff7_tex_keep_oldest(const ff7_tex_keep *p)
{
    int best = -1;
    for (int i = 0; i < FF7_TEX_KEEP_N; i++) {
        const ff7_tex_keep_entry *e = &p->e[i];
        if (!e->live || e->used || e->freed_frame == p->frame) continue;
        if (best < 0 || (uint32_t)(e->freed_at - p->e[best].freed_at) > 0x80000000u) best = i;
    }
    return best;
}

/* Entry i's free texture goes (its handle to be destroyed). */
static inline uint16_t ff7_tex_keep_evict(ff7_tex_keep *p, int i)
{
    ff7_tex_keep_entry *e = &p->e[i];
    e->live = 0;
    p->free_bytes -= e->bytes;
    p->evicted++;
    p->evicted_bytes += e->bytes;
    return e->handle;
}

enum { FF7_TEX_KEEP_OFF = -1, FF7_TEX_KEEP_TOO_BIG = -2, FF7_TEX_KEEP_FULL = -3 };

/* Where a new texture of this size will be kept: an empty entry, else the entry of the least recently freed free
 * texture (destroyed first: *evict = 1, *evict_handle). FF7_TEX_KEEP_TOO_BIG: bigger than the budget; FF7_TEX_KEEP_FULL:
 * every entry holds a texture in use or one freed this frame; FF7_TEX_KEEP_OFF. The new texture is not kept then. */
static inline int ff7_tex_keep_room(ff7_tex_keep *p, uint64_t bytes, int *evict, uint16_t *evict_handle)
{
    *evict = 0;
    if (!p->budget) return FF7_TEX_KEEP_OFF;
    if (bytes > p->budget) {
        p->too_big++;
        return FF7_TEX_KEEP_TOO_BIG;
    }
    for (int i = 0; i < FF7_TEX_KEEP_N; i++)
        if (!p->e[i].live) return i;
    const int i = ff7_tex_keep_oldest(p);
    if (i < 0) {
        p->full++;
        return FF7_TEX_KEEP_FULL;
    }
    *evict = 1;
    *evict_handle = ff7_tex_keep_evict(p, i);
    return i;
}

/* A new texture made for entry i (from ff7_tex_keep_room): held. An entry that still names the same handle is stale
 * (its texture was destroyed elsewhere and bgfx gave the number out again): forgotten, so it can never be given out
 * for its old key. */
static inline void ff7_tex_keep_put(ff7_tex_keep *p, int i, uint16_t handle, const char *key, uint64_t bytes,
                                    uint32_t w, uint32_t h)
{
    for (int k = 0; k < FF7_TEX_KEEP_N; k++) {
        ff7_tex_keep_entry *o = &p->e[k];
        if (k == i || !o->live || o->handle != handle) continue;
        if (!o->used) p->free_bytes -= o->bytes;
        o->live = 0;
        p->stale++;
    }
    ff7_tex_keep_entry *e = &p->e[i];
    e->bytes = bytes;
    e->hash = ff7_tex_keep_hash(key);
    snprintf(e->key, sizeof e->key, "%s", key);
    e->w = w;
    e->h = h;
    e->handle = handle;
    e->live = 1;
    e->used = 1;
    e->freed_at = 0;
    e->freed_frame = 0;
    p->puts++;
}

/* The game frees a texture: 1 when it is a kept one (now free: not to be destroyed; freed twice, it stays free), 0 when
 * it is not kept (destroy it as before). */
static inline int ff7_tex_keep_release(ff7_tex_keep *p, uint16_t handle)
{
    for (int i = 0; i < FF7_TEX_KEEP_N; i++) {
        ff7_tex_keep_entry *e = &p->e[i];
        if (!e->live || e->handle != handle) continue;
        if (e->used) {
            e->used = 0;
            e->freed_at = ++p->clock;
            e->freed_frame = p->frame;
            p->free_bytes += e->bytes;
        }
        return 1;
    }
    return 0;
}

/* Down to `most` bytes: the least recently freed textures (freed before this frame) go, their handles into out (room for
 * max), to be destroyed; returns how many. */
static inline int ff7_tex_keep_trim_to(ff7_tex_keep *p, uint64_t most, uint16_t *out, int max)
{
    int n = 0;
    while (n < max && p->free_bytes > most) {
        const int i = ff7_tex_keep_oldest(p);
        if (i < 0) break;
        out[n++] = ff7_tex_keep_evict(p, i);
    }
    return n;
}

static inline int ff7_tex_keep_trim(ff7_tex_keep *p, uint16_t *out, int max) { return ff7_tex_keep_trim_to(p, p->budget, out, max); }

/* A frame has gone by: what was freed before it may now be destroyed. */
static inline void ff7_tex_keep_next_frame(ff7_tex_keep *p)
{
    p->frame++;
}

/* The renderer's shutdown: every free texture's handle into out (room for FF7_TEX_KEEP_N), to be destroyed; the held
 * ones forgotten (left to the game's own unload, destroyed then as any texture that is not kept). Nothing is kept
 * afterwards (budget 0). Returns how many. */
static inline int ff7_tex_keep_drop(ff7_tex_keep *p, uint16_t *out)
{
    int n = 0;
    for (int i = 0; i < FF7_TEX_KEEP_N; i++) {
        ff7_tex_keep_entry *e = &p->e[i];
        if (!e->live) continue;
        if (!e->used) out[n++] = e->handle;
        e->live = 0;
    }
    p->free_bytes = 0;
    p->budget = 0;
    return n;
}

/* FF7_TEXKEEP_MB's text: the budget in MB (0: off, stock), FF7_TEX_KEEP_DEFAULT_MB when unset or empty, -1 when not
 * understood (the default then, logged): digits only, at most FF7_TEX_KEEP_MAX_MB. */
static inline int ff7_tex_keep_parse_mb(const char *e)
{
    if (!e || !*e) return FF7_TEX_KEEP_DEFAULT_MB;
    while (*e == ' ' || *e == '\t') e++;
    if (*e < '0' || *e > '9') return -1;
    long v = 0;
    while (*e >= '0' && *e <= '9') {
        v = v * 10 + (*e - '0');
        if (v > FF7_TEX_KEEP_MAX_MB) return -1;
        e++;
    }
    while (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n') e++;
    return *e ? -1 : (int)v;
}

#endif
