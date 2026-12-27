/* Draws FFNx's post shaders (the last pass of a frame: the CRT filters, Sharpen and the scaling) as they were before
 * 0.2.2 and as they are now, on this Mac's GPU, and compares the pictures: tests/nx/test_post_shader.py makes the
 * shaders (bgfx's shaderc, Metal) and runs this.
 *
 * usage: post_shader_draw <dir> [first]    <dir>/<post|ntscj>.<before|after|cells|before_reads|after_reads>.msl
 *   first                          stop after the first combination that is not as it should be
 *   FF7_POST_PICTURES=<dir>        also write the pictures of the styled filters there (.ppm)
 *   FF7_POST_SCENE=<file.ppm>      draw that picture (P6, 8 bit) and not the one made here
 * exit: 0 all as it should be, 1 not, 2 it could not draw, 77 no GPU to draw with */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SCENE_W = 1708, SCENE_H = 960 };   /* the scene target of a 16:9 picture at internal scale 2 */
enum { BEFORE, AFTER, CELLS, BEFORE_READS, AFTER_READS, SHADERS };
static const char *const shader_names[SHADERS] = { "before", "after", "cells", "before_reads", "after_reads" };

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLTexture> scene, lut;
static id<MTLSamplerState> samplers[2];   /* 0: plain bilinear, 1: 16x anisotropic, as FFNx's post pass has it */
static int fails;

static void __attribute__((noreturn)) die(NSString *what) { fprintf(stderr, "%s\n", what.UTF8String); exit(2); }

/* ---- the test picture: what a battle's frame has in it, made here ---- */
static unsigned noise(unsigned x, unsigned y) { unsigned h = x * 374761393u + y * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return (h ^ (h >> 16)) & 255; }

static void scene_pixel(int x, int y, float c[3])
{
    /* sky, then ground with a rough texture of 6 x 6 texels */
    const float v = (float)y / SCENE_H, u = (float)x / SCENE_W;
    const float ground = 0.55f + 0.06f * sinf(u * 9.0f);
    if (v < ground) { c[0] = 0.10f + 0.5f * v; c[1] = 0.16f + 0.45f * v; c[2] = 0.45f + 0.35f * v; }
    else { const float n = noise(x / 6, y / 6) / 255.0f; c[0] = 0.30f + 0.25f * n; c[1] = 0.24f + 0.2f * n; c[2] = 0.12f + 0.1f * n; }
    /* bodies: discs and a slanted blade with hard edges (no antialiasing in the scene target) */
    for (int i = 0; i < 5; i++) {
        const float dx = x - (220.0f + 300.0f * i), dy = y - (430.0f + 40.0f * (i % 2)), r = 60.0f + 14.0f * i;
        if (dx * dx + dy * dy < r * r) { const float l = 0.45f + 0.5f * (1.0f - (dx + dy + 2 * r) / (4 * r)); c[0] = l * (i % 3 == 0); c[1] = l * (i % 3 != 2); c[2] = l * (i % 3 != 1); }
    }
    if (fabsf(y - 250.0f - 0.31f * (x - 700)) < 7.0f && x > 700 && x < 1200) c[0] = c[1] = c[2] = 0.93f;
    /* fine texture: stripes 1, 2, 3 and 4 texels wide, down and across, and noise a texel wide */
    if (y >= 40 && y < 140 && x >= 60 && x < 860) { const int w = 1 + (x - 60) / 200; c[0] = c[1] = c[2] = ((((x - 60) % 200 < 100 ? x : y) / w) & 1) ? 0.95f : 0.05f; }
    if (y >= 40 && y < 140 && x >= 900 && x < 1100) c[0] = c[1] = c[2] = noise(x, y) / 255.0f;
    /* a menu window: blue slope, white frame, rows of letter-like strokes with a dark shadow */
    if (y >= 720 && y < 940 && x >= 40 && x < 1668) {
        const float t = (float)(y - 720) / 220;
        c[0] = 0.02f; c[1] = 0.05f * (1 - t); c[2] = 0.55f * (1 - t) + 0.12f;
        if (y < 726 || y >= 934 || x < 46 || x >= 1662) c[0] = c[1] = c[2] = 0.8f;
        const int row = (y - 740) / 48, ly = (y - 740) % 48, lx = (x - 70) % 26, ch = (x - 70) / 26;
        if (y >= 740 && row < 4 && ly < 30 && x >= 70 && x < 1620 && noise(ch, row) > 60) {
            const unsigned g = noise(ch * 7 + 1, row);
            for (int s = 1; s >= 0; s--) {   /* the shadow two texels down and right, then the letter */
                const int px = lx - 2 * s, py = ly - 2 * s;
                if (px < 0 || px >= 18 || py < 0 || py >= 28) continue;
                const int on = ((g & 1) && px < 4) || ((g & 2) && px >= 14) || ((g & 4) && py < 4) || ((g & 8) && py >= 12 && py < 16) || ((g & 16) && py >= 24) || ((g & 32) && abs(px * 28 - py * 18) < 40);
                if (on) c[0] = c[1] = c[2] = s ? 0.05f : 0.92f;
            }
        }
    }
}

static id<MTLTexture> texture(MTLPixelFormat f, int w, int h, MTLTextureUsage use)
{
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];
    d.usage = use;
    d.storageMode = MTLStorageModeShared;   /* Apple silicon, as the shaderc this needs */
    return [dev newTextureWithDescriptor:d];
}

static void make_scene(void)
{
    int w = SCENE_W, h = SCENE_H, max = 0;
    unsigned char *ppm = NULL;
    const char *file = getenv("FF7_POST_SCENE");
    if (file) {
        FILE *f = fopen(file, "rb");
        if (!f || fscanf(f, "P6 %d %d %d", &w, &h, &max) != 3 || max != 255 || fgetc(f) == EOF) die(@"FF7_POST_SCENE: not a P6 picture of 8 bits");
        ppm = malloc((size_t)w * h * 3);
        if (fread(ppm, 3, (size_t)w * h, f) != (size_t)w * h) die(@"FF7_POST_SCENE: too short");
        fclose(f);
    }
    uint16_t *px = malloc((size_t)w * h * 8);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float c[3];
            if (ppm) for (int i = 0; i < 3; i++) c[i] = ppm[((size_t)y * w + x) * 3 + i] / 255.0f;
            else scene_pixel(x, y, c);
            uint16_t *p = px + ((size_t)y * w + x) * 4;
            for (int i = 0; i < 3; i++) p[i] = (uint16_t)lrintf(fminf(fmaxf(c[i], 0), 1) * 65535);
            p[3] = (uint16_t)(noise(x / 40, y / 40) * 257);   /* blended draws leave any alpha behind */
        }
    scene = texture(MTLPixelFormatRGBA16Unorm, w, h, MTLTextureUsageShaderRead);
    [scene replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:px bytesPerRow:(size_t)w * 8];
    free(px); free(ppm);

    /* the NTSC-J program's gamut table (4096 x 64: red, then blue across, green down): red and green mixed a little */
    unsigned char *t = malloc(4096 * 64 * 4);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 4096; x++) {
            unsigned char *p = t + (y * 4096 + x) * 4;
            const int r = (x & 63) * 255 / 63, g = y * 255 / 63, b = (x >> 6) * 255 / 63;
            p[0] = (r * 9 + g) / 10; p[1] = (g * 9 + r) / 10; p[2] = b; p[3] = 255;
        }
    lut = texture(MTLPixelFormatRGBA8Unorm, 4096, 64, MTLTextureUsageShaderRead);
    [lut replaceRegion:MTLRegionMake2D(0, 0, 4096, 64) mipmapLevel:0 withBytes:t bytesPerRow:4096 * 4];
    free(t);
}

/* ---- drawing ---- */
static NSString *const vertex_msl = @"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct V { float4 pos [[position]]; float4 c [[user(locn0)]]; float2 uv [[user(locn1), centroid_perspective]]; };\n"
    "vertex V whole(uint i [[vertex_id]]) { float2 p = float2(i & 1, i >> 1); V v; v.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1); v.c = float4(0); v.uv = p; return v; }\n";

static id<MTLRenderPipelineState> pipeline(NSString *path, MTLPixelFormat target)
{
    NSError *e = nil;
    NSString *src = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:&e];
    if (!src) die([NSString stringWithFormat:@"%@: %@", path, e]);
    id<MTLLibrary> vl = [dev newLibraryWithSource:vertex_msl options:nil error:&e];
    if (!vl) die(e.description);
    id<MTLLibrary> fl = [dev newLibraryWithSource:src options:nil error:&e];
    if (!fl) die([NSString stringWithFormat:@"%@: %@", path, e]);
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [vl newFunctionWithName:@"whole"];
    d.fragmentFunction = [fl newFunctionWithName:@"xlatMtlMain" constantValues:[MTLFunctionConstantValues new] error:&e];
    if (!d.fragmentFunction) die([NSString stringWithFormat:@"%@: %@", path, e]);
    d.colorAttachments[0].pixelFormat = target;
    id<MTLRenderPipelineState> p = [dev newRenderPipelineStateWithDescriptor:d error:&e];
    if (!p) die([NSString stringWithFormat:@"%@: %@", path, e]);
    return p;
}

static void draw(id<MTLRenderPipelineState> p, id<MTLTexture> out, int aniso, const float flags[4], void *pixels, size_t bpp)
{
    @autoreleasepool {
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = out;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 1, 0);
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:p];
        [enc setFragmentBytes:flags length:16 atIndex:0];
        [enc setFragmentTexture:scene atIndex:0];
        [enc setFragmentTexture:lut atIndex:10];
        [enc setFragmentSamplerState:samplers[aniso] atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) die([NSString stringWithFormat:@"the GPU refused a draw: %@", cb.error]);
        [out getBytes:pixels bytesPerRow:out.width * bpp fromRegion:MTLRegionMake2D(0, 0, out.width, out.height) mipmapLevel:0];
    }
}

static void picture(const char *name, const unsigned char *rgba, int w, int h)
{
    const char *dir = getenv("FF7_POST_PICTURES");
    if (!dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) die([NSString stringWithFormat:@"%s: cannot write", path]);
    fprintf(f, "P6 %d %d 255\n", w, h);
    for (int i = 0; i < w * h; i++) fwrite(rgba + i * 4, 1, 3, f);
    fclose(f);
}

/* ---- comparing ---- */
#define FAIL(...) do { printf("FAIL %s: ", name); printf(__VA_ARGS__); printf("\n"); fails++; } while (0)

static int off(const unsigned char *a, const unsigned char *b, int channels)
{
    int m = 0;
    for (int i = 0; i < channels; i++) { const int d = abs(a[i] - b[i]); if (d > m) m = d; }
    return m;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc < 2) { fprintf(stderr, "usage: %s <dir> [first]\n", argv[0]); return 64; }
        dev = MTLCreateSystemDefaultDevice();
        if (!dev) { printf("no Metal device\n"); return 77; }
        queue = [dev newCommandQueue];
        for (int i = 0; i < 2; i++) {
            MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
            d.minFilter = d.magFilter = MTLSamplerMinMagFilterLinear;
            d.mipFilter = MTLSamplerMipFilterLinear;
            d.sAddressMode = d.tAddressMode = MTLSamplerAddressModeClampToEdge;
            d.maxAnisotropy = i ? 16 : 1;
            samplers[i] = [dev newSamplerStateWithDescriptor:d];
        }
        make_scene();

        static const char *const programs[] = { "post", "ntscj" };
        static const int sizes[2][2] = { { 1280, 720 }, { 1920, 1080 } };   /* handheld, docked */
        printf("%-44s %5s %5s   %s\n", "", "reads", "", "against the old shader's picture");
        printf("%-44s %5s %5s   %-9s %s\n", "combination", "old", "new", "bilinear", "as drawn (16x anisotropic)");
        for (int prog = 0; prog < 2; prog++) {
            id<MTLRenderPipelineState> ps[SHADERS];
            for (int s = 0; s < SHADERS; s++)
                ps[s] = pipeline([NSString stringWithFormat:@"%s/%s.%s.msl", argv[1], programs[prog], shader_names[s]],
                                 s >= CELLS ? MTLPixelFormatRGBA32Float : MTLPixelFormatRGBA8Unorm);
            for (int size = 0; size < 2; size++) {
                const int w = sizes[size][0], h = sizes[size][1], n = w * h;
                id<MTLTexture> out8 = texture(MTLPixelFormatRGBA8Unorm, w, h, MTLTextureUsageRenderTarget);
                id<MTLTexture> outf = texture(MTLPixelFormatRGBA32Float, w, h, MTLTextureUsageRenderTarget);
                unsigned char *old = malloc(n * 4), *plain = malloc(n * 4), *now = malloc(n * 4), *now_plain = malloc(n * 4);
                float *cells = malloc(n * 16), *reads_old = malloc(n * 16), *reads_new = malloc(n * 16);
                /* style: FSHDRFlags.z (0 off, 1 classic, 2-4 the styled filters); bits: 1 curvature, 2 vignette, 4 Sharpen at 5, 8 HDR */
                for (int style = 0; style <= 4; style++)
                    for (int bits = 0; bits < 16; bits++) {
                        if (size && (prog || bits & 8)) continue;   /* docked: the usual program without HDR */
                        if (fails && argc > 2) return 1;
                        const float flags[4] = { bits & 8 ? 1 : 0, 200, style, (bits & 3) + (bits & 4 ? 20 : 0) };
                        static const char *const styles[] = { "off", "classic", "tv", "sharp", "soft" };
                        char name[96];
                        snprintf(name, sizeof name, "%s-%d-%s%s%s%s%s", programs[prog], h, styles[style], bits & 1 ? "-curve" : "", bits & 2 ? "-vignette" : "", bits & 4 ? "-sharpen" : "", bits & 8 ? "-hdr" : "");
                        draw(ps[BEFORE], out8, 1, flags, old, 4);
                        draw(ps[AFTER], out8, 1, flags, now, 4);
                        draw(ps[BEFORE_READS], outf, 1, flags, reads_old, 16);
                        draw(ps[AFTER_READS], outf, 1, flags, reads_new, 16);
                        int ro = 0, rn = 0, rn_least = 1000;
                        for (int i = 0; i < n; i++) {
                            const int a = (int)reads_old[i * 4], b = (int)reads_new[i * 4];
                            if (a > ro) ro = a;
                            if (b > rn) rn = b;
                            if (b < rn_least) rn_least = b;
                            if (b > a) { FAIL("pixel %d,%d reads %d times, %d before", i % w, i / w, b, a); break; }
                        }
                        if (style < 2) {   /* classic and off: the same picture to the bit, alpha too */
                            int bad = 0;
                            for (int i = 0; i < n; i++) bad += off(old + i * 4, now + i * 4, 4) != 0;
                            if (bad) FAIL("%d pixels are not the old shader's", bad);
                            printf("%-44s %5d %5d   %s\n", name, ro, rn, bad ? "NOT THE SAME" : "the same");
                            continue;
                        }
                        if (rn != 6) FAIL("a pixel reads up to %d times: the filter has six cells", rn);
                        if (rn_least != (bits & 1 ? 0 : 6)) FAIL("the pixel with the fewest reads has %d", rn_least);
                        draw(ps[BEFORE], out8, 0, flags, plain, 4);
                        draw(ps[AFTER], out8, 0, flags, now_plain, 4);
                        draw(ps[CELLS], outf, 0, flags, cells, 16);
                        /* The GPU takes a read's level and anisotropy from how far its place moves inside a block of 2 x 2
                         * pixels. The filter's places jump from cell to cell, so only a block with a jump in it could have
                         * had a filtered read; everywhere else the old picture was the plain bilinear one */
                        int worst_plain = 0, worst = 0, moved = 0, outside = 0, aniso_seen = 0, alpha = 0;
                        double sum = 0;
                        for (int i = 0; i < n; i++) {
                            const int x = i % w, y = i / w, d0 = off(plain + i * 4, now + i * 4, 3), d1 = off(old + i * 4, now + i * 4, 3);
                            if (d0 > worst_plain) worst_plain = d0;
                            if (d1 > worst) worst = d1;
                            for (int c = 0; c < 3; c++) sum += abs(old[i * 4 + c] - now[i * 4 + c]);
                            alpha += now[i * 4 + 3] != 255;
                            aniso_seen += off(now + i * 4, now_plain + i * 4, 4) != 0;
                            if (d1 <= 1) continue;
                            moved++;
                            const float *q = cells + ((y & ~1) * w + (x & ~1)) * 4;
                            if (!memcmp(q, q + 4, 12) && !memcmp(q, q + w * 4, 12) && !memcmp(q, q + w * 4 + 4, 12)) outside++;
                        }
                        if (worst_plain > 1) FAIL("%d of 255 away from the old shader's bilinear picture", worst_plain);
                        if (outside) FAIL("%d pixels away from every cell edge changed", outside);
                        if (aniso_seen) FAIL("%d pixels still depend on anisotropic filtering", aniso_seen);
                        if (alpha) FAIL("%d pixels are not opaque", alpha);
                        printf("%-44s %5d %5d   max %-5d %4.1f%% of pixels by more than 1, max %d, mean %.2f\n", name, ro, rn, worst_plain, 100.0 * moved / n, worst, sum / n / 3);
                        if (!(bits & 12) && !prog) {
                            char file[128];
                            snprintf(file, sizeof file, "%s-old", name); picture(file, old, w, h);
                            snprintf(file, sizeof file, "%s-new", name); picture(file, now, w, h);
                        }
                    }
                free(old); free(plain); free(now); free(now_plain); free(cells); free(reads_old); free(reads_new);
            }
        }
        printf(fails ? "%d FAILED\n" : "all as they should be\n", fails);
        return fails ? 1 : 0;
    }
}
