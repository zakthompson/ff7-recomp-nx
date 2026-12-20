/* test_fb_keep.c: the pure decisions of src/host/ff7_fb_keep.h (FF7_SWIRL_KEEP: framebuffer capture textures kept
 * between uses, S1c Task 10). Built by tools/test_nx_pure.sh.
 *
 * A fake renderer stands for bgfx: it hands out texture handles, counts creates and destroys, and keeps each texture's
 * pixels as "black" or "stale" (a previous capture's picture). The battle loop runs as FFNx runs it: 4 captures at the
 * swirl's start (create + blit), 4 unloads at its end; then a dock change (another size), an HDR change (another
 * format), more captures than slots, double frees, the renderer's resize and shutdown. After every blit each texture
 * must read black wherever the blit did not write, and every handle the fake made must be destroyed exactly once by
 * the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff7_fb_keep.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

/* ---- a fake bgfx: textures with a pixel grid (0 black, 1 stale, 2 this capture's picture) ---- */
#define MAXTEX 64
#define MAXPX (64 * 64)
typedef struct { int alive, destroyed, w, h, fmt; unsigned char px[MAXPX]; } faketex;
static faketex tex[MAXTEX];
static int ntex, creates, destroys;

static uint16_t fake_create(int w, int h, int fmt, int black)
{
    faketex *t = &tex[ntex];
    t->alive = 1;
    t->w = w;
    t->h = h;
    t->fmt = fmt;
    memset(t->px, black ? 0 : 1, sizeof t->px);   /* made without contents: anything (stale) */
    creates++;
    return (uint16_t)ntex++;
}
static void fake_destroy(uint16_t hd)
{
    CHECK(hd < ntex && tex[hd].alive);
    tex[hd].alive = 0;
    tex[hd].destroyed++;
    destroys++;
}
static void fake_fill(uint16_t hd, int x, int y, int w, int h, unsigned char v)
{
    faketex *t = &tex[hd];
    CHECK(x >= 0 && y >= 0 && x + w <= t->w && y + h <= t->h);
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) t->px[j * t->w + i] = v;
}

/* ---- FFNx's three calls, as patches/ffnx/nx-0023 makes them ---- */
static ff7_fb_keep_pool pool;
static int keep = 1;

static uint16_t create_blit(int w, int h, int fmt)   /* Renderer::createBlitTexture */
{
    if (!keep) return fake_create(w, h, fmt, 1);   /* stock: zero-filled, immutable */
    const int k = ff7_fb_keep_take(&pool, (uint16_t)w, (uint16_t)h, (uint16_t)fmt);
    if (k >= 0) return pool.s[k].handle;
    int evict;
    uint16_t old;
    const int slot = ff7_fb_keep_room(&pool, &evict, &old);
    if (evict) fake_destroy(old);
    const uint16_t hd = fake_create(w, h, fmt, 0);
    if (slot >= 0) ff7_fb_keep_put(&pool, slot, hd, (uint16_t)w, (uint16_t)h, (uint16_t)fmt);
    else {
        /* not kept: made as stock does (zero-filled) */
        memset(tex[hd].px, 0, sizeof tex[hd].px);
    }
    return hd;
}

/* Renderer::blitTexture: copies copy_w x copy_h at (0, dst_y) when copies */
static void blit(uint16_t hd, int copies, int dst_y, int copy_w, int copy_h)
{
    uint16_t w, h, fmt;
    if (ff7_fb_keep_pad_due(&pool, hd, &w, &h, &fmt)) {
        CHECK(w == tex[hd].w && h == tex[hd].h && fmt == tex[hd].fmt);
        ff7_fb_rect r[3];
        const int n = ff7_fb_pad_rects(w, h, copies, (uint16_t)dst_y, (uint16_t)copy_w, (uint16_t)copy_h, r);
        for (int i = 0; i < n; i++) fake_fill(hd, r[i].x, r[i].y, r[i].w, r[i].h, 0);
    }
    if (copies) fake_fill(hd, 0, dst_y, copy_w, copy_h, 2);
}

static void delete_texture(uint16_t hd)   /* Renderer::deleteTexture */
{
    if (ff7_fb_keep_release(&pool, hd)) {
        memset(tex[hd].px, 1, sizeof tex[hd].px);   /* its picture is stale from now on */
        return;
    }
    fake_destroy(hd);
}

static void drop(int forget_used)   /* Renderer::reset (0) and destroyAll (1) */
{
    uint16_t out[FF7_FB_KEEP_N];
    const int n = ff7_fb_keep_drop(&pool, forget_used, out);
    for (int i = 0; i < n; i++) fake_destroy(out[i]);
}

/* every pixel of the texture is the picture where the blit wrote and black elsewhere */
static int reads_right(uint16_t hd, int copies, int dst_y, int copy_w, int copy_h)
{
    const faketex *t = &tex[hd];
    for (int j = 0; j < t->h; j++)
        for (int i = 0; i < t->w; i++) {
            const int in = copies && i < copy_w && j >= dst_y && j < dst_y + copy_h;
            if (t->px[j * t->w + i] != (in ? 2 : 0)) return 0;
        }
    return 1;
}

/* one swirl: 4 captures of w x h (full cover, or with an uncovered strip), then the 4 unloads; returns the creates */
static int swirl(int w, int h, int fmt, int dst_y, int copy_w, int copy_h, uint16_t got[4])
{
    const int c0 = creates;
    for (int i = 0; i < 4; i++) {
        got[i] = create_blit(w, h, fmt);
        blit(got[i], 1, dst_y, copy_w, copy_h);
        CHECK(reads_right(got[i], 1, dst_y, copy_w, copy_h));
    }
    for (int i = 0; i < 4; i++) delete_texture(got[i]);
    return creates - c0;
}

static int all_destroyed_once(void)
{
    for (int i = 0; i < ntex; i++)
        if (tex[i].alive || tex[i].destroyed != 1) return 0;
    return 1;
}

static void reset_all(int k)
{
    memset(&pool, 0, sizeof pool);
    memset(tex, 0, sizeof tex);
    ntex = creates = destroys = 0;
    keep = k;
}

static void test_battles(void)
{
    reset_all(1);
    uint16_t a[4], b[4];
    CHECK(swirl(48, 40, 1, 0, 48, 40, a) == 4);                   /* battle 1: 4 made */
    CHECK(destroys == 0);                                          /* none destroyed at its end */
    for (int k = 0; k < 5; k++) {                                  /* battles 2..6: the same 4, none made */
        CHECK(swirl(48, 40, 1, 0, 48, 40, b) == 0);
        for (int i = 0; i < 4; i++) CHECK(b[i] == a[i]);
    }
    CHECK(destroys == 0);
    /* a capture partly outside the framebuffer: a kept (stale) texture reads black outside the copy */
    CHECK(swirl(48, 40, 1, 3, 45, 30, b) == 0);
    CHECK(swirl(48, 40, 1, 0, 48, 40, b) == 0);
    /* a dock change: another size; the old free ones are replaced one by one, never more than 4 alive */
    CHECK(swirl(64, 60, 1, 0, 64, 60, b) == 4);
    CHECK(destroys == 4);
    CHECK(swirl(64, 60, 1, 0, 64, 60, b) == 0);
    /* an HDR change: same size, another format */
    CHECK(swirl(64, 60, 2, 0, 64, 60, b) == 4);
    CHECK(destroys == 8);
    int alive = 0;
    for (int i = 0; i < ntex; i++) alive += tex[i].alive;
    CHECK(alive == FF7_FB_KEEP_N);
    drop(1);                                                       /* shutdown: the free ones destroyed */
    CHECK(all_destroyed_once());
}

static void test_more_than_slots(void)
{
    reset_all(1);
    uint16_t h[6];
    for (int i = 0; i < 6; i++) {                                  /* 6 at once: 4 kept, 2 made as stock (black) */
        h[i] = create_blit(32, 32, 1);
        blit(h[i], 1, 0, 30, 32);                                  /* a 2-pixel column the blit does not reach */
        CHECK(reads_right(h[i], 1, 0, 30, 32));
    }
    CHECK(creates == 6);
    for (int i = 0; i < 6; i++) delete_texture(h[i]);
    CHECK(destroys == 2);                                          /* the 2 not kept destroyed, the 4 kept alive */
    delete_texture(h[0]);                                          /* a second free of a kept texture: no destroy */
    CHECK(destroys == 2);
    uint16_t g = create_blit(32, 32, 1);                           /* still taken again */
    CHECK(g == h[0] || g == h[1] || g == h[2] || g == h[3]);
    blit(g, 0, 0, 0, 0);                                           /* nothing copied: the whole texture black */
    CHECK(reads_right(g, 0, 0, 0, 0));
    /* a resize with g still held: the 3 free ones destroyed, g kept until its unload */
    drop(0);
    CHECK(destroys == 5);
    CHECK(tex[g].alive);
    delete_texture(g);                                             /* back to its slot, free */
    CHECK(destroys == 5);
    drop(1);
    CHECK(all_destroyed_once());
}

static void test_shutdown_with_held(void)
{
    reset_all(1);
    uint16_t h = create_blit(16, 16, 1);
    blit(h, 1, 0, 16, 16);
    drop(1);                                                       /* shutdown: a held one is forgotten, not destroyed */
    CHECK(tex[h].alive && destroys == 0);
    delete_texture(h);                                             /* the game's unload destroys it, as any texture */
    CHECK(all_destroyed_once());
}

static void test_stock(void)
{
    reset_all(0);                                                  /* FF7_SWIRL_KEEP=0: made and destroyed each time */
    uint16_t a[4];
    CHECK(swirl(48, 40, 1, 2, 40, 30, a) == 4);
    CHECK(swirl(48, 40, 1, 0, 48, 40, a) == 4);
    CHECK(all_destroyed_once());
}

/* the rectangles and the copy tile the texture exactly once, for every placement */
static void test_pad_rects(void)
{
    static unsigned char cover[MAXPX];
    int bad = 0;
    for (int w = 1; w <= 9 && !bad; w++)
        for (int h = 1; h <= 9 && !bad; h++)
            for (int copies = 0; copies <= 1; copies++)
                for (int y = 0; y <= h + 1; y++)
                    for (int cw = 0; cw <= w + 1; cw++)
                        for (int ch = 0; ch <= h + 1; ch++) {
                            ff7_fb_rect r[3];
                            const int n = ff7_fb_pad_rects((uint16_t)w, (uint16_t)h, copies, (uint16_t)y, (uint16_t)cw,
                                                           (uint16_t)ch, r);
                            if (n < 1 && !(copies && y == 0 && cw >= w && ch >= h)) bad++;
                            if (n > 3) bad++;
                            memset(cover, 0, sizeof cover);
                            for (int k = 0; k < n; k++) {
                                if (r[k].w == 0 || r[k].h == 0 || r[k].x + r[k].w > w || r[k].y + r[k].h > h) bad++;
                                for (int j = r[k].y; j < r[k].y + r[k].h && j < h; j++)
                                    for (int i = r[k].x; i < r[k].x + r[k].w && i < w; i++) cover[j * w + i]++;
                            }
                            /* the blit as Renderer::blitTexture makes it: inside the texture, clipped */
                            const int writes = copies && cw && ch && y < h;
                            if (writes)
                                for (int j = y; j < y + ch && j < h; j++)
                                    for (int i = 0; i < cw && i < w; i++) cover[j * w + i]++;
                            for (int i = 0; i < w * h; i++)
                                if (cover[i] != 1) { bad++; break; }
                        }
    CHECK(bad == 0);
    /* Switch 1 handheld, 16:9: a swirl half (854 x 960) the framebuffer covers whole: nothing to clear */
    ff7_fb_rect r[3];
    CHECK(ff7_fb_pad_rects(854, 960, 1, 0, 854, 960, r) == 0);
    /* one column short (a rounding at the framebuffer's edge): one 1 x 960 strip */
    CHECK(ff7_fb_pad_rects(854, 960, 1, 0, 853, 960, r) == 1 && r[0].x == 853 && r[0].w == 1 && r[0].h == 960);
}

static void test_parse(void)
{
    CHECK(ff7_fb_keep_parse(NULL) == 1);
    CHECK(ff7_fb_keep_parse("") == 1);
    CHECK(ff7_fb_keep_parse("1") == 1);
    CHECK(ff7_fb_keep_parse(" 0 ") == 0);
    CHECK(ff7_fb_keep_parse("0\r\n") == 0);
    CHECK(ff7_fb_keep_parse("off") == -1);
    CHECK(ff7_fb_keep_parse("10") == -1);
    CHECK(ff7_fb_keep_parse("2") == -1);
}

int main(void)
{
    test_battles();
    test_more_than_slots();
    test_shutdown_with_held();
    test_stock();
    test_pad_rects();
    test_parse();
    if (fails) {
        printf("test_fb_keep: %d FAILED\n", fails);
        return 1;
    }
    printf("test_fb_keep: ok\n");
    return 0;
}
