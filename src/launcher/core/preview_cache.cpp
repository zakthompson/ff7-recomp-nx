// preview_cache.cpp: the Get-mods preview pictures (LauncherActivity.java:1567-1593). A picture is fetched once into
// catalogs/previews/<hex of Java's String.hashCode>.img and decoded on demand, halved until it is at most max_w wide
// (BitmapFactory's inSampleSize loop). The UI makes the texture from the RGBA with nvgCreateImageRGBA (Task 15).
#include <cstdio>

#include "fsutil.hpp"
#include "log.hpp"
#include "mod_catalog.hpp"

// stb_image from borealis' nanovg folder, static so it clashes with nothing (borealis has its own copy in its own TU)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <borealis/extern/nanovg/stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace ff7l {
namespace {
constexpr size_t MAX_PICTURE_BYTES = 16u * 1024 * 1024;
constexpr long long MAX_PICTURE_PIXELS = 16LL * 1024 * 1024;   // stb decodes to full RGBA first: 64 MB at the cap
}  // namespace

PreviewCache::PreviewCache(const Paths &p, Fetcher fetch) : p_(p), fetch_(std::move(fetch)) {}

// Integer.toHexString(s.hashCode()): h = 31*h + c over UTF-16 code units, as an unsigned 32-bit number
std::string PreviewCache::java_hash_hex(const std::string &s) {
    uint32_t h = 0;
    auto unit = [&](uint32_t u) { h = 31u * h + u; };
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        size_t len = 1;
        if (c >= 0xC0 && c < 0xE0) { cp = c & 0x1F; len = 2; }
        else if (c >= 0xE0 && c < 0xF0) { cp = c & 0x0F; len = 3; }
        else if (c >= 0xF0 && c < 0xF8) { cp = c & 0x07; len = 4; }
        bool ok = i + len <= s.size();
        for (size_t k = 1; ok && k < len; k++) {
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) ok = false;
            else cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        }
        if (!ok) { unit(c); i++; continue; }   // not UTF-8: the byte as one unit
        if (cp >= 0x10000) { cp -= 0x10000; unit(0xD800 + (cp >> 10)); unit(0xDC00 + (cp & 0x3FF)); }
        else unit(cp);
        i += len;
    }
    char buf[16];
    std::snprintf(buf, sizeof buf, "%x", h);
    return buf;
}

std::string PreviewCache::file_for(const std::string &url) const {
    return p_.catalogs() + "/previews/" + java_hash_hex(url) + ".img";
}

bool PreviewCache::fetch(const std::string &url, std::string *err) {
    const std::string f = file_for(url);
    if (is_file(f)) return true;
    std::string resolved = resolve_link(url);
    if (resolved.empty()) {   // a raw link is tried only when it is plain http(s); anything else (ftp:, file:) fails closed
        const std::string l = lower_ascii(jtrim(url));
        if (l.rfind("http://", 0) != 0 && l.rfind("https://", 0) != 0) { if (err) *err = "not a picture link"; return false; }
        resolved = url;
    }
    std::string body, e;
    if (!fetch_ || !fetch_(resolved, body, &e)) {
        if (err) *err = e.empty() ? "download failed" : e;
        return false;
    }
    if (body.empty()) { if (err) *err = "empty picture"; return false; }
    if (body.size() > MAX_PICTURE_BYTES) { if (err) *err = "picture is over 16 MB"; return false; }
    return write_atomic(f, body, err);
}

bool PreviewCache::decode(const std::string &file, int max_w, Rgba &out) {
    bool ok = false;
    const std::string data = read_file(file, &ok);
    return ok && decode_bytes(data, max_w, out);
}

bool PreviewCache::decode_bytes(const std::string &data, int max_w, Rgba &out) {
    if (data.empty() || data.size() > MAX_PICTURE_BYTES) return false;
    const unsigned char *src = (const unsigned char *)data.data();
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(src, (int)data.size(), &w, &h, &comp) || w <= 0 || h <= 0) return false;
    if ((long long)w * h > MAX_PICTURE_PIXELS) { log("launcher: preview too large to decode (%dx%d)", w, h); return false; }
    stbi_uc *px = stbi_load_from_memory(src, (int)data.size(), &w, &h, &comp, 4);
    if (!px) return false;
    int s = 1;
    while (max_w > 0 && w / s > max_w) s *= 2;
    out.w = (w + s - 1) / s;
    out.h = (h + s - 1) / s;
    out.px.assign((size_t)out.w * out.h * 4, 0);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            unsigned sum[4] = {0, 0, 0, 0};
            unsigned n = 0;
            for (int yy = y * s; yy < h && yy < (y + 1) * s; yy++)
                for (int xx = x * s; xx < w && xx < (x + 1) * s; xx++) {
                    const stbi_uc *q = px + ((size_t)yy * w + xx) * 4;
                    for (int c = 0; c < 4; c++) sum[c] += q[c];
                    n++;
                }
            uint8_t *o = &out.px[((size_t)y * out.w + x) * 4];
            for (int c = 0; c < 4; c++) o[c] = (uint8_t)((sum[c] + n / 2) / n);
        }
    stbi_image_free(px);
    return true;
}

}  // namespace ff7l
