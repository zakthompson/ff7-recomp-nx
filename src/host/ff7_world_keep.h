/*
 * ff7_world_keep.h - an external world mesh stays loaded between visits to the world map (FF7_WORLDMESH_KEEP; S1c Task 28). Pure
 * decisions, header only; the loading, the lines and the textures are FFNx's (patches/ffnx/nx-0031: ff7/world/renderer.cpp).
 * Tests: tests/nx/test_world_keep.c.
 *
 * The game leaves the world map for every battle, town and menu, and FFNx loads the whole mesh again at every return.
 *
 * May the kept mesh be used again? Two things decide what a load makes:
 *   - which files it asks for: the map's own, and on the overworld one of two for each of four story steps; and which of its
 *     textures and which facts about them it reads (settings). That is ff7_wk_key.
 *   - what each file's name opens: a mod's Conditional folder can change that during the run. The caller keeps every name the load
 *     asked for with what it opened then, and asks again (ff7_paths_source): FF7_WK_SOURCE.
 *
 * Is there room to keep it? On both consoles the textures and buffers come from the host heap, which the game, FFNx and the mods
 * use too. The mesh stays only while the heap has FF7_WK_RESERVE free beside it, and room for a second one: when another one is
 * loaded in its place, the old one's textures go at the end of that frame. Asked when the map is left, and while the mesh is
 * kept every FF7_WK_FRAMES frames and before each FF7_WK_BYTES of new textures (ff7_wk_due).
 *
 * The reserve, from Switch 1's logs (2,048 MB of heap): the most one 10 s step of play has taken is 134 MB, and the most a whole
 * game with a texture pack has used is 497 MB. 512 MB is more than either.
 */
#ifndef FF7_WORLD_KEEP_H
#define FF7_WORLD_KEEP_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FF7_WK_RESERVE (512ull << 20)
#define FF7_WK_HANDLES 1024u           /* bgfx texture numbers (4,096 in all) left to the game and the mods */
#define FF7_WK_FRAMES 30u
#define FF7_WK_BYTES (16ull << 20)

/* ---- which mesh ---- */
#define FF7_WK_FILES 5
#define FF7_WK_READS_ALPHA 1u          /* settings: the textures' alpha was looked at */
#define FF7_WK_READS_MAPS 2u           /* ... their normal and PBR maps were loaded */
typedef struct {
    int map_type;
    unsigned settings;
    int files;
    char file[FF7_WK_FILES][24];       /* without folder and ending, in the order they are loaded */
} ff7_wk_key;

enum { FF7_WK_SAME, FF7_WK_MAP, FF7_WK_STORY, FF7_WK_SETTINGS, FF7_WK_SOURCE };

/* What the world map asks for now. The loader loads exactly k->file. */
static inline void ff7_wk_ask(ff7_wk_key *k, int map_type, int progress, unsigned settings)
{
    k->map_type = map_type;
    k->settings = settings;
    k->files = 1;
    snprintf(k->file[0], sizeof k->file[0], "wm%d", map_type);
    if (map_type != 0) return;
    for (int step = 0; step < 4; step++) snprintf(k->file[k->files++], sizeof k->file[0], "wm0_%d_%d", step, progress > step);
}
static inline int ff7_wk_change(const ff7_wk_key *kept, const ff7_wk_key *now)
{
    if (kept->map_type != now->map_type) return FF7_WK_MAP;
    if (kept->files != now->files) return FF7_WK_STORY;
    for (int i = 0; i < now->files; i++) if (strcmp(kept->file[i], now->file[i])) return FF7_WK_STORY;
    return kept->settings != now->settings ? FF7_WK_SETTINGS : FF7_WK_SAME;
}
static inline const char *ff7_wk_change_name(int change)
{
    switch (change) {
    case FF7_WK_SAME: return "the same mesh";
    case FF7_WK_MAP: return "another map";
    case FF7_WK_STORY: return "another story step";
    case FF7_WK_SETTINGS: return "other textures are read";
    default: return "a file comes from another place";
    }
}

/* ---- the room ---- */
typedef struct {
    int64_t free_bytes;                /* of the host heap; at least this much is free. -1: the platform cannot tell */
    uint64_t kept;                     /* the mesh's */
    uint32_t textures, handles_left;   /* the mesh's textures; the numbers bgfx has left */
} ff7_wk_memory;
enum { FF7_WK_ROOM, FF7_WK_SHORT_MEMORY, FF7_WK_SHORT_HANDLES };

static inline uint64_t ff7_wk_add(uint64_t a, uint64_t b) { return a > UINT64_MAX - b ? UINT64_MAX : a + b; }
/* The free bytes that are enough with `coming` more about to be made: a platform may stop counting there. */
static inline int64_t ff7_wk_enough(uint64_t kept, uint64_t coming)
{
    const uint64_t n = ff7_wk_add(ff7_wk_add(FF7_WK_RESERVE, kept), coming);
    return n > INT64_MAX ? INT64_MAX : (int64_t)n;
}
static inline int ff7_wk_room(const ff7_wk_memory *m, uint64_t coming)
{
    if (m->free_bytes >= 0 && (uint64_t)m->free_bytes < ff7_wk_add(ff7_wk_add(FF7_WK_RESERVE, m->kept), coming)) return FF7_WK_SHORT_MEMORY;
    return (uint64_t)m->handles_left < (uint64_t)m->textures + FF7_WK_HANDLES ? FF7_WK_SHORT_HANDLES : FF7_WK_ROOM;
}
/* The kept mod textures (ff7_tex_keep.h: `kept` bytes nobody uses) give way by the same rule, and first: their free bytes count
 * beside the reserve and what a kept mesh asks for (`mesh`: its bytes while it is kept, else 0). */
static inline uint64_t ff7_wk_with_textures(uint64_t mesh, uint64_t kept) { return ff7_wk_add(mesh, kept); }
static inline int ff7_wk_textures_go(int64_t free_bytes, uint64_t mesh, uint64_t kept, uint64_t coming)
{
    const ff7_wk_memory m = { free_bytes, ff7_wk_with_textures(mesh, kept), 0, UINT32_MAX };
    return kept && ff7_wk_room(&m, coming) == FF7_WK_SHORT_MEMORY;
}
/* A texture's or a buffer's memory: the driver takes whole pages. */
static inline uint64_t ff7_wk_pages(uint64_t bytes) { return ff7_wk_add(bytes, 4095) & ~(uint64_t)4095; }

typedef struct { uint32_t frames; uint64_t bytes; } ff7_wk_watch;
/* A texture of `coming` bytes is about to be made, or a frame has ended: is it time to look at the memory? */
static inline int ff7_wk_due(ff7_wk_watch *w, uint64_t coming, int frame_end)
{
    w->bytes = ff7_wk_add(w->bytes, coming);
    if (frame_end) w->frames++;
    if (w->frames < FF7_WK_FRAMES && w->bytes < FF7_WK_BYTES) return 0;
    w->frames = 0;
    w->bytes = 0;
    return 1;
}
#endif
