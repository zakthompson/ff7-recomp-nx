/* test_tex_keep.c: the pure decisions of src/host/ff7_tex_keep.h (FF7_TEXKEEP_MB: mod replacement textures kept on the
 * GPU after the game frees them, S1c Task 11). Built by tools/test_nx_pure.sh.
 *
 * A fake bgfx hands out texture handles as bgfx does (the most recently freed number first), remembers what each
 * texture shows (the file and source it was made from) and fails on a destroy of a texture that is not alive. A fake
 * mod overlay answers what a path opens now (a Conditional folder can change it). The loads and frees run in the order
 * patches/ffnx/nx-0024 makes them (ff7r_tex_keep_load, Renderer::deleteTexture, the frame, destroyAll), with its check
 * that the open served the source the key names. Every texture a
 * load returns must show exactly what that load asked for, and every handle made must be destroyed exactly once by the
 * end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff7_tex_keep.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* ---- a fake bgfx ---- */
#define MAXTEX 4096
typedef struct { int alive; char shows[400]; uint64_t bytes; } faketex;
static faketex tex[MAXTEX];
static uint16_t freelist[MAXTEX];
static int nfree, nnext, creates, destroys, alive_bytes_peak;
static uint64_t alive_bytes;

static uint16_t fake_create(const char *shows, uint64_t bytes)
{
    const uint16_t h = nfree ? freelist[--nfree] : (uint16_t)nnext++;
    CHECK(h < MAXTEX && !tex[h].alive);
    tex[h].alive = 1;
    snprintf(tex[h].shows, sizeof tex[h].shows, "%s", shows);
    tex[h].bytes = bytes;
    alive_bytes += bytes;
    if ((int)(alive_bytes >> 20) > alive_bytes_peak) alive_bytes_peak = (int)(alive_bytes >> 20);
    creates++;
    return h;
}
static void fake_destroy(uint16_t h)
{
    CHECK(h < MAXTEX && tex[h].alive);   /* never twice, never one that was not made */
    if (h >= MAXTEX || !tex[h].alive) return;
    tex[h].alive = 0;
    alive_bytes -= tex[h].bytes;
    freelist[nfree++] = h;
    destroys++;
}

/* ---- a fake mod overlay: what a path opens now ---- */
static int night;   /* a Conditional folder's condition (the game's time of day) */
static int extract_fails;   /* a mod's file cannot be served (SD full, a read error): the game folder's file opens */
static const char *source_of(const char *path)
{
    if (strstr(path, "/field/"))
        return night ? "2a:Night/field/x.dds" : "1a:Base/field/x.dds";
    if (strstr(path, "/menu/")) return "0a:Echo-S/menu";
    return "game";
}

/* ---- FFNx, as patches/ffnx/nx-0024 makes the calls ---- */
static ff7_tex_keep pool;
static int said_evict, said_big, said_full, said_opened, said_stale, loads_from_file;

static void trim(void)
{
    uint16_t gone[64];
    int n;
    while ((n = ff7_tex_keep_trim(&pool, gone, 64)) > 0) {
        for (int i = 0; i < n; i++) fake_destroy(gone[i]);
        said_evict = 1;
    }
}

/* ff7r_tex_keep_load: a mod texture file (bytes: what the file decodes to) */
static uint16_t load(const char *path, int png, int srgb, uint64_t bytes)
{
    const char *src = source_of(path);
    char shows[400];
    snprintf(shows, sizeof shows, "%c%c %s from %s", png ? 'p' : 'b', srgb ? 's' : 'l', path, src);
    char key[FF7_TEX_KEEP_KEY];
    if (!pool.budget || !ff7_tex_keep_make_key(key, sizeof key, png, srgb, path, src)) {
        loads_from_file++;
        return fake_create(shows, bytes);
    }
    uint32_t w, h;
    const int k = ff7_tex_keep_take(&pool, key, &w, &h);
    if (k >= 0) {
        CHECK(w == (uint32_t)(bytes >> 10) && h == 1);
        return pool.e[k].handle;
    }
    loads_from_file++;
    /* the open (the path mapping): a mod's file whose extraction fails opens the game folder's file of that name;
     * ff7_paths_source_opened then says the source named was not what opened */
    const char *opened = extract_fails ? "game" : src;
    snprintf(shows, sizeof shows, "%c%c %s from %s", png ? 'p' : 'b', srgb ? 's' : 'l', path, opened);
    const uint16_t hd = fake_create(shows, bytes);
    if (strcmp(opened, src)) {   /* not kept under src's name: stock */
        said_opened = 1;
        return hd;
    }
    int evict;
    uint16_t old;
    const int slot = ff7_tex_keep_room(&pool, bytes, &evict, &old);
    if (evict) {
        fake_destroy(old);
        said_evict = 1;
    }
    if (slot >= 0) {
        const uint32_t stale = pool.stale;
        ff7_tex_keep_put(&pool, slot, hd, key, bytes, (uint32_t)(bytes >> 10), 1);
        if (pool.stale != stale) said_stale = 1;
    }
    else if (slot == FF7_TEX_KEEP_TOO_BIG) said_big = 1;
    else if (slot == FF7_TEX_KEEP_FULL) said_full = 1;
    trim();
    return hd;
}

/* Renderer::deleteTexture */
static void game_free(uint16_t h)
{
    if (ff7_tex_keep_release(&pool, h)) {
        trim();
        return;
    }
    fake_destroy(h);
}

/* the frame (Renderer::ff7rFrame) */
static void frame(void)
{
    ff7_tex_keep_next_frame(&pool);
    trim();
}

/* destroyAll */
static void shutdown_renderer(void)
{
    static uint16_t gone[FF7_TEX_KEEP_N];
    const int n = ff7_tex_keep_drop(&pool, gone);
    for (int i = 0; i < n; i++) fake_destroy(gone[i]);
}

static int shows(uint16_t h, int png, int srgb, const char *path)
{
    char want[400];
    snprintf(want, sizeof want, "%c%c %s from %s", png ? 'p' : 'b', srgb ? 's' : 'l', path, source_of(path));
    return tex[h].alive && !strcmp(tex[h].shows, want);
}

static void reset(uint64_t budget_mb)
{
    memset(&pool, 0, sizeof pool);
    pool.budget = budget_mb << 20;
    memset(tex, 0, sizeof tex);
    nfree = nnext = creates = destroys = alive_bytes_peak = 0;
    alive_bytes = 0;
    said_evict = said_big = said_full = said_opened = said_stale = loads_from_file = 0;
    night = extract_fails = 0;
}

static void end_clean(void)   /* everything made is destroyed exactly once by the end */
{
    for (int i = 0; i < nnext; i++) CHECK(!tex[i].alive);
    CHECK(creates == destroys);
}

#define MB (1ull << 20)
static const char *menu[4] = { "g/mods/Textures/menu/usfont_a_h_00.dds", "g/mods/Textures/menu/usfont_a_h_12.dds",
                               "g/mods/Textures/menu/usfont_a_l_00.dds", "g/mods/Textures/menu/btl_win_00.dds" };

int main(void)
{
    /* 1. battle ends and field returns: the menu pages are made once, then taken again; nothing destroyed meanwhile */
    reset(64);
    {
        uint16_t first[4], h[4];
        for (int i = 0; i < 4; i++) first[i] = load(menu[i], 0, 1, 2 * MB);
        CHECK(creates == 4);
        for (int round = 0; round < 6; round++) {
            for (int i = 0; i < 4; i++) game_free(round ? h[i] : first[i]);   /* the mode change frees them */
            frame();
            for (int i = 0; i < 4; i++) {
                h[i] = load(menu[i], 0, 1, 2 * MB);                              /* and loads them again */
                CHECK(h[i] == first[i] && shows(h[i], 0, 1, menu[i]));
            }
            frame();
        }
        CHECK(creates == 4 && destroys == 0 && pool.hits == 24 && pool.free_bytes == 0);
        for (int i = 0; i < 4; i++) game_free(h[i]);
        CHECK(pool.free_bytes == 8 * MB);
        shutdown_renderer();
        end_clean();
    }

    /* 2. the key is exact: another path, decoder, sRGB or source never gets a kept texture */
    reset(64);
    {
        const char *p = "g/mods/Textures/field/md1_1_00.dds";
        uint16_t a = load(p, 0, 1, MB);
        game_free(a);
        frame();
        uint16_t b = load("g/mods/Textures/field/md1_1_01.dds", 0, 1, MB);   /* path */
        CHECK(b != a && shows(b, 0, 1, "g/mods/Textures/field/md1_1_01.dds"));
        uint16_t c = load(p, 1, 1, MB);                                       /* libpng instead of bimg */
        CHECK(c != a && shows(c, 1, 1, p));
        uint16_t d = load(p, 0, 0, MB);                                       /* linear (a normal map) */
        CHECK(d != a && shows(d, 0, 0, p));
        night = 1;                                                            /* a Conditional folder now active */
        uint16_t e = load(p, 0, 1, MB);
        CHECK(e != a && shows(e, 0, 1, p));
        night = 0;
        uint16_t f = load(p, 0, 1, MB);                                       /* the same again: the kept one */
        CHECK(f == a && shows(f, 0, 1, p));
        CHECK(creates == 5 && pool.hits == 1);
        uint16_t all[] = { b, c, d, e, f };
        for (int i = 0; i < 5; i++) game_free(all[i]);
        shutdown_renderer();
        end_clean();
        /* keys: the path's length first, so a '|' in a path cannot make one key spell another */
        char k1[FF7_TEX_KEEP_KEY], k2[FF7_TEX_KEEP_KEY];
        CHECK(ff7_tex_keep_make_key(k1, sizeof k1, 0, 1, "a|b", "c") && ff7_tex_keep_make_key(k2, sizeof k2, 0, 1, "a", "b|c"));
        CHECK(strcmp(k1, k2) != 0);
        char longp[400];
        memset(longp, 'x', sizeof longp - 1);
        longp[sizeof longp - 1] = 0;
        CHECK(!ff7_tex_keep_make_key(k1, sizeof k1, 0, 1, longp, "game"));   /* too long: not kept */
    }

    /* 2b. memory is short (patches/ffnx/nx-0039): the textures nobody uses go, whatever the budget; held ones and this frame's stay */
    reset(64);
    {
        uint16_t h[4], gone[64];
        for (int i = 0; i < 4; i++) h[i] = load(menu[i], 0, 1, 2 * MB);
        game_free(h[0]);
        game_free(h[1]);
        frame();
        game_free(h[2]);                                                      /* in this frame */
        const int n = ff7_tex_keep_trim_to(&pool, 0, gone, 64);
        CHECK(n == 2 && gone[0] == h[0] && gone[1] == h[1] && pool.free_bytes == 2 * MB);
        for (int i = 0; i < n; i++) fake_destroy(gone[i]);
        CHECK(shows(h[2], 0, 1, menu[2]) && shows(h[3], 0, 1, menu[3]));
        frame();
        CHECK(ff7_tex_keep_trim_to(&pool, 0, gone, 64) == 1 && gone[0] == h[2] && pool.free_bytes == 0);
        fake_destroy(gone[0]);
        CHECK(load(menu[0], 0, 1, 2 * MB) != 0 && creates == 5);              /* its file is read again, and kept again */
        for (int i = 0; i < nnext; i++) if (tex[i].alive) game_free((uint16_t)i);
        shutdown_renderer();
        end_clean();
    }

    /* 3. a path too long for a key: made and destroyed as stock */
    reset(64);
    {
        char longp[400];
        memset(longp, 'y', sizeof longp - 1);
        longp[sizeof longp - 1] = 0;
        uint16_t a = load(longp, 0, 1, MB);
        game_free(a);
        CHECK(destroys == 1 && pool.free_bytes == 0);
        frame();
        uint16_t b = load(longp, 0, 1, MB);
        CHECK(creates == 2 && shows(b, 0, 1, longp));
        game_free(b);
        end_clean();
    }

    /* 4. the budget: the least recently freed go first, only free ones count, never one freed this frame */
    reset(10);
    {
        char p[8][64];
        uint16_t h[8];
        for (int i = 0; i < 5; i++) {
            snprintf(p[i], sizeof p[i], "g/mods/Textures/battle/t%d.dds", i);
            h[i] = load(p[i], 0, 1, 4 * MB);
        }
        CHECK(said_evict == 0 && alive_bytes == 20 * MB);                    /* held: 20 MB, over the budget: fine */
        for (int i = 0; i < 5; i++) game_free(h[i]);                          /* t0 first ... t4 last */
        CHECK(destroys == 0 && pool.free_bytes == 20 * MB);                   /* this frame's: not yet */
        frame();
        CHECK(destroys == 3 && pool.free_bytes == 8 * MB && said_evict);      /* t0, t1, t2 gone */
        CHECK(!tex[h[0]].alive && !tex[h[1]].alive && !tex[h[2]].alive && tex[h[3]].alive && tex[h[4]].alive);
        uint16_t a = load(p[0], 0, 1, 4 * MB);                                 /* made again */
        CHECK(shows(a, 0, 1, p[0]) && creates == 6);
        uint16_t b = load(p[3], 0, 1, 4 * MB);                                 /* kept */
        CHECK(b == h[3] && shows(b, 0, 1, p[3]) && creates == 6);
        game_free(a);
        game_free(b);                    /* free: t4 (an earlier frame), t0, t3 (this one) = 12 MB: t4 goes at once */
        CHECK(pool.free_bytes == 8 * MB && !tex[h[4]].alive && tex[a].alive && tex[b].alive);
        frame();
        CHECK(pool.free_bytes == 8 * MB);
        /* bigger than the budget: not kept, destroyed at its free */
        uint16_t big = load("g/mods/Textures/flevel/huge.dds", 0, 1, 11 * MB);
        CHECK(said_big && pool.too_big == 1);
        const int before = destroys;
        game_free(big);
        CHECK(destroys == before + 1);
        shutdown_renderer();
        end_clean();
    }

    /* 5. one unload frees a texture twice (a mod's stand-in for palettes without an image sits in several slots), with
     * the budget already full: never destroyed in between, never destroyed twice */
    reset(3);
    {
        uint16_t filler = load("g/mods/Textures/menu/filler.dds", 0, 1, 3 * MB);
        game_free(filler);
        frame();
        uint16_t p0 = load("g/mods/Textures/menu/usfont_b_l_00.dds", 0, 1, 2 * MB);    /* slot 0 */
        uint16_t def = load("g/mods/Textures/menu/usfont_b_l_00.dds", 0, 1, 2 * MB);   /* the stand-in: its own load */
        CHECK(def != p0);                                                    /* p0 is held: never shared */
        /* palettes 2, 4, 5 use the stand-in; then the animated map's handles, p0 among them, freed again */
        uint16_t slots[7] = { p0, 0, def, 0, def, def, p0 };
        for (int i = 0; i < 7; i++) if (slots[i]) game_free(slots[i]);       /* common_unload_texture */
        /* the filler (an earlier frame's) went; p0 and the stand-in stay over the budget until the frame ends */
        CHECK(!tex[filler].alive && tex[p0].alive && tex[def].alive && destroys == 1 && pool.free_bytes == 4 * MB);
        frame();
        CHECK(!tex[p0].alive && tex[def].alive && pool.free_bytes == 2 * MB);   /* p0 was freed first */
        shutdown_renderer();
        end_clean();
    }

    /* 6. a texture in use is never given out again, never evicted; a second load of it makes its own */
    reset(4);
    {
        const char *p = menu[0];
        uint16_t a = load(p, 0, 1, 3 * MB);
        uint16_t b = load(p, 0, 1, 3 * MB);
        CHECK(a != b && shows(a, 0, 1, p) && shows(b, 0, 1, p));
        frame();
        CHECK(tex[a].alive && tex[b].alive && destroys == 0);
        game_free(a);
        uint16_t c = load(p, 0, 1, 3 * MB);
        CHECK(c == a);                                                       /* the free one, not b (held) */
        uint16_t d = load(p, 0, 1, 3 * MB);
        CHECK(d != a && d != b);
        game_free(b);
        game_free(c);
        game_free(d);
        frame();
        CHECK(pool.free_bytes <= 4 * MB);
        CHECK(ff7_tex_keep_release(&pool, 4000) == 0);                       /* not a kept one: destroy as stock */
        shutdown_renderer();
        end_clean();
    }

    /* 7. the shutdown: free ones destroyed, held ones forgotten and destroyed later by the game's own unload; nothing
     * kept afterwards */
    reset(64);
    {
        uint16_t a = load(menu[0], 0, 1, MB), b = load(menu[1], 0, 1, MB);
        game_free(a);
        shutdown_renderer();
        CHECK(!tex[a].alive && tex[b].alive);
        game_free(b);                                                        /* not kept any more: destroyed */
        CHECK(!tex[b].alive);
        uint16_t c = load(menu[0], 0, 1, MB);
        CHECK(shows(c, 0, 1, menu[0]));
        uint32_t w, h;
        int ev;
        uint16_t old;
        CHECK(ff7_tex_keep_take(&pool, "x", &w, &h) < 0 && ff7_tex_keep_room(&pool, 1, &ev, &old) == FF7_TEX_KEEP_OFF);
        game_free(c);
        end_clean();
    }

    /* 8. off (FF7_TEXKEEP_MB=0): every load opens the file, every free destroys */
    reset(0);
    {
        for (int r = 0; r < 3; r++) {
            uint16_t a = load(menu[0], 0, 1, MB);
            CHECK(shows(a, 0, 1, menu[0]));
            game_free(a);
            frame();
        }
        CHECK(creates == 3 && destroys == 3 && loads_from_file == 3);
        end_clean();
    }

    /* 9. every entry held: the next texture is not kept (said); a free one from an earlier frame makes room */
    reset(2048);
    {
        static uint16_t h[FF7_TEX_KEEP_N + 1];
        char p[64];
        for (int i = 0; i <= FF7_TEX_KEEP_N; i++) {
            snprintf(p, sizeof p, "g/mods/Textures/x/%d.dds", i);
            h[i] = load(p, 0, 1, 1024);
        }
        CHECK(said_full && pool.full == 1);
        game_free(h[FF7_TEX_KEEP_N]);                                        /* the one not kept: destroyed */
        CHECK(!tex[h[FF7_TEX_KEEP_N]].alive);
        game_free(h[0]);                                                     /* kept, free */
        said_full = 0;
        uint16_t x = load("g/mods/Textures/x/new.dds", 0, 1, 1024);
        CHECK(said_full);                                                    /* freed this frame: not yet replaced */
        game_free(x);
        frame();
        said_full = 0;
        uint16_t y = load("g/mods/Textures/x/new2.dds", 0, 1, 1024);
        CHECK(!said_full && !tex[h[0]].alive && shows(y, 0, 1, "g/mods/Textures/x/new2.dds"));
        game_free(y);
        for (int i = 1; i < FF7_TEX_KEEP_N; i++) game_free(h[i]);
        shutdown_renderer();
        end_clean();
    }

    /* 10. a kept texture destroyed elsewhere and its number given out again: the old entry is forgotten */
    reset(64);
    {
        uint16_t a = load(menu[0], 0, 1, MB);
        game_free(a);
        frame();
        /* (not a path nx-0024 knows of: a direct bgfx::destroy of a mod texture) */
        tex[a].alive = 0;
        alive_bytes -= tex[a].bytes;
        freelist[nfree++] = a;
        destroys++;
        uint16_t b = load(menu[1], 0, 1, MB);                                /* gets a's number */
        CHECK(b == a && pool.stale == 1 && said_stale && shows(b, 0, 1, menu[1]));
        game_free(b);
        frame();
        uint16_t c = load(menu[0], 0, 1, MB);                                /* never b's texture */
        CHECK(shows(c, 0, 1, menu[0]));
        game_free(c);
        shutdown_renderer();
        end_clean();
    }

    /* 11. a save state load: every texture freed (once each), then the restored sets loaded again: all kept */
    reset(64);
    {
        uint16_t h[4];
        for (int i = 0; i < 4; i++) h[i] = load(menu[i], 0, 1, MB);
        for (int i = 0; i < 4; i++) game_free(h[i]);                         /* ss_before_load */
        for (int i = 0; i < 4; i++) CHECK(load(menu[i], 0, 1, MB) == h[i]);  /* ss_after_load, same frame */
        CHECK(creates == 4);
        for (int i = 0; i < 4; i++) game_free(h[i]);
        shutdown_renderer();
        end_clean();
    }

    /* 13. a mod's file that cannot be served: the game folder's file opens under the mod's name. Not kept (said), so a
     * later load, served again, never gets the game folder's picture; and nothing kept is taken while it fails */
    reset(64);
    {
        extract_fails = 1;
        uint16_t a = load(menu[0], 0, 1, MB);
        CHECK(said_opened && strstr(tex[a].shows, "from game") && pool.puts == 0);
        game_free(a);                                                         /* stock: destroyed */
        CHECK(!tex[a].alive);
        frame();
        extract_fails = 0;
        uint16_t b = load(menu[0], 0, 1, MB);
        CHECK(shows(b, 0, 1, menu[0]) && loads_from_file == 2);
        game_free(b);
        frame();
        CHECK(load(menu[0], 0, 1, MB) == b && loads_from_file == 2);          /* served once: kept and taken */
        game_free(b);
        shutdown_renderer();
        end_clean();
    }

    /* 12. FF7_TEXKEEP_MB's text */
    CHECK(ff7_tex_keep_parse_mb(NULL) == FF7_TEX_KEEP_DEFAULT_MB);
    CHECK(ff7_tex_keep_parse_mb("") == FF7_TEX_KEEP_DEFAULT_MB);
    CHECK(ff7_tex_keep_parse_mb("0") == 0);
    CHECK(ff7_tex_keep_parse_mb("32") == 32);
    CHECK(ff7_tex_keep_parse_mb(" 128 \r\n") == 128);
    CHECK(ff7_tex_keep_parse_mb("2048") == 2048);
    CHECK(ff7_tex_keep_parse_mb("2049") == -1);
    CHECK(ff7_tex_keep_parse_mb("99999999999999999999") == -1);
    CHECK(ff7_tex_keep_parse_mb("-1") == -1);
    CHECK(ff7_tex_keep_parse_mb("64MB") == -1);
    CHECK(ff7_tex_keep_parse_mb("on") == -1);

    if (fails) {
        printf("test_tex_keep: %d FAILED\n", fails);
        return 1;
    }
    printf("test_tex_keep: ok\n");
    return 0;
}
