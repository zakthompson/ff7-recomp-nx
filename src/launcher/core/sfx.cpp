// sfx.cpp: Sfx.java's decoding, ported line for line (the Java line numbers are in sfx.hpp).
#include "sfx.hpp"

#include <algorithm>
#include <cstdio>
#include <regex>

// vorbisfile.h defines static ov_callbacks tables in the header: GCC counts them unused under -Wall -Werror
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#include <vorbis/vorbisfile.h>
#pragma GCC diagnostic pop

#include "cancel.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_info.hpp"

namespace Sfx {

namespace {

const int ADAPT[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};   // :130
constexpr size_t MAX_BYTES = 8u << 20;   // :145 (len > 8 << 20)
constexpr uint32_t MIN_RATE = 8000, MAX_RATE = 192000;   // beyond the Java: no menu sound is outside this
constexpr size_t MAX_LINE = 256;   // a config.toml line longer than this is skipped before std::regex sees it

unsigned u16(const std::string &b, size_t p) { return (uint8_t)b[p] | ((unsigned)(uint8_t)b[p + 1] << 8); }
uint32_t u32(const std::string &b, size_t p) { return u16(b, p) | ((uint32_t)u16(b, p + 2) << 16); }
int16_t s16(const std::string &b, size_t p) { return (int16_t)(uint16_t)u16(b, p); }

}  // namespace

bool decode_stock(const std::string &fmt, const std::string &dat, int id, Pcm &out) {
    if (id < 1) return false;
    bool ok = false;
    const std::string f = ff7l::read_file(fmt, &ok);
    if (!ok) return false;
    size_t p = 0;
    for (int n = 1; n < id; n++) {   // walk to the entry
        if (p + 42 > f.size()) return false;
        const uint32_t len = u32(f, p);
        p += 42 + (len == 0 ? 0 : u16(f, p + 40));
    }
    if (p + 42 > f.size()) return false;
    const uint32_t len = u32(f, p), off = u32(f, p + 4);
    const unsigned tag = u16(f, p + 24), ch = u16(f, p + 26);
    const uint32_t rate = u32(f, p + 28);
    const unsigned align = u16(f, p + 36), cb = u16(f, p + 40);
    // (the Java's len is an int: a length with the top bit set is negative there, and over 8 MB here)
    if (len == 0 || ch < 1 || ch > 2 || rate < MIN_RATE || rate > MAX_RATE || len > MAX_BYTES) return false;
    FILE *fp = std::fopen(dat.c_str(), "rb");
    if (!fp) return false;
    std::string data(len, '\0');
    const bool got = std::fseek(fp, (long)off, SEEK_SET) == 0 && std::fread(data.data(), 1, len, fp) == len;   // readFully
    std::fclose(fp);
    if (!got) return false;
    std::vector<int16_t> pcm;
    if (tag == 1) {
        pcm.resize(len / 2);
        for (size_t i = 0; i < pcm.size(); i++) pcm[i] = s16(data, 2 * i);
    } else if (tag == 2 && cb >= 4 && align >= 7 * ch) {
        const size_t ncoef = u16(f, p + 44);
        if (p + 46 + 4 * ncoef > f.size()) return false;
        std::vector<int> c1(ncoef), c2(ncoef);
        for (size_t i = 0; i < ncoef; i++) { c1[i] = s16(f, p + 46 + 4 * i); c2[i] = s16(f, p + 48 + 4 * i); }
        pcm = adpcm(reinterpret_cast<const uint8_t *>(data.data()), data.size(), (int)ch, (int)align, c1, c2);
    } else return false;
    if (pcm.empty()) return false;   // nothing decoded (no coefficients, a short block, one byte of PCM)
    out.channels = (int)ch;
    out.rate = (int)rate;
    out.samples = std::move(pcm);
    return true;
}

std::vector<int16_t> adpcm(const uint8_t *d, size_t n, int ch, int align, const std::vector<int> &c1,
                           const std::vector<int> &c2) {
    std::vector<int16_t> out;
    if (c1.empty() || c2.size() != c1.size() || ch < 1 || align < 7 * ch) return out;
    const size_t blocks = n / (size_t)align;
    const size_t per_block = 2 + (size_t)(align - 7 * ch) * 2 / (size_t)ch;
    out.reserve((blocks + 1) * per_block * (size_t)ch);
    const size_t cap = (blocks + 1) * per_block * (size_t)ch;   // the Java's array size: the nibble writes stop there
    std::vector<int> pred(ch), delta(ch), s1(ch), s2(ch);
    auto i16 = [&](size_t q) { return (int)(int16_t)(uint16_t)(d[q] | (d[q + 1] << 8)); };
    for (size_t base = 0; base + 7 * (size_t)ch <= n; base += (size_t)align) {
        const size_t end = std::min(n, base + (size_t)align);
        size_t q = base;
        for (int c = 0; c < ch; c++) pred[c] = std::min((int)d[q++], (int)c1.size() - 1);
        for (int c = 0; c < ch; c++) { delta[c] = i16(q); q += 2; }
        for (int c = 0; c < ch; c++) { s1[c] = i16(q); q += 2; }
        for (int c = 0; c < ch; c++) { s2[c] = i16(q); q += 2; }
        for (int c = 0; c < ch; c++) out.push_back((int16_t)s2[c]);
        for (int c = 0; c < ch; c++) out.push_back((int16_t)s1[c]);
        int k = 0;
        for (; q < end; q++) {
            for (int half = 0; half < 2; half++) {
                const int nib = half == 0 ? (d[q] >> 4) & 15 : d[q] & 15;
                const int c = k++ % ch;
                const int64_t pr = ((int64_t)s1[c] * c1[pred[c]] + (int64_t)s2[c] * c2[pred[c]]) >> 8;
                int64_t v = pr + (int64_t)((nib & 8) ? nib - 16 : nib) * delta[c];
                v = std::max<int64_t>(-32768, std::min<int64_t>(32767, v));
                if (out.size() < cap) out.push_back((int16_t)v);
                s2[c] = s1[c];
                s1[c] = (int)v;
                // the Java's int wraps in the multiply; the int64 here is cut to 32 bits afterwards: the same for any
                // stream a real encoder makes, different only for hostile ones
                delta[c] = (int32_t)(uint32_t)std::max<int64_t>(16, ((int64_t)ADAPT[nib] * delta[c]) >> 8);
            }
        }
    }
    return out;
}

std::map<int, std::string> mod_sounds(const std::string &profile, const std::string &cache_dir) {
    std::map<int, std::string> out;
    if (profile.empty() || !ff7l::is_file(profile)) return out;
    ff7l::make_dirs(cache_dir);
    // config.toml: [<id>] then shuffle|sequential = [ <first>, ... ]: the first entry of an id's first such line
    std::map<int, std::string> mapped;
    const std::string cfg = ff7l::mod_files(profile, cache_dir, {"sfx/config.toml"})[0];
    if (!cfg.empty()) {
        static const std::regex SECTION("^\\s*\\[\\s*\"?(\\d+)\"?\\s*\\]"), FIRST("^\\s*(shuffle|sequential)\\s*=\\s*\\[\\s*(\\d+)");
        bool ok = false;
        const std::string text = ff7l::read_file(cfg, &ok);
        int section = -1;
        size_t pos = 0;
        while (ok && pos < text.size()) {
            size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) nl = text.size();
            std::string l = text.substr(pos, nl - pos);
            pos = nl + 1;
            if (!l.empty() && l.back() == '\r') l.pop_back();
            if (l.size() > MAX_LINE) continue;   // std::regex recurses per character: a hostile line could overflow a pool thread's stack
            std::smatch m;
            if (std::regex_search(l, m, SECTION)) {
                if (!ff7l::jparse_int(m[1].str(), &section)) {   // NumberFormatException: the Java stopped reading
                    ff7l::log("sfx/config.toml: section %s is not a number", m[1].str().c_str());
                    break;
                }
                continue;
            }
            const std::string t = ff7l::jtrim(l);
            if (!t.empty() && t[0] == '[') { section = -1; continue; }
            if (section >= 0 && std::regex_search(l, m, FIRST) && !mapped.count(section)) mapped[section] = m[2].str();
        }
    }
    std::vector<std::string> rels;
    std::vector<int> ids;
    for (int id : USED) {
        if (mapped.count(id)) { rels.push_back("sfx/" + mapped[id] + ".ogg"); ids.push_back(id); }
        rels.push_back("sfx/" + std::to_string(id) + ".ogg");
        ids.push_back(id);
    }
    const std::vector<std::string> hit = ff7l::mod_files(profile, cache_dir, rels);
    for (size_t i = 0; i < hit.size(); i++)
        if (!out.count(ids[i]) && !hit[i].empty() && ff7l::is_file(hit[i])) out[ids[i]] = hit[i];
    return out;
}

bool decode_ogg(const std::string &file, Pcm &out) {
    OggVorbis_File vf;
    if (ov_fopen(file.c_str(), &vf) != 0) return false;   // (closes the file itself on failure)
    bool ok = false;
    const vorbis_info *vi = ov_info(&vf, -1);
    if (vi && (vi->channels == 1 || vi->channels == 2) && vi->rate >= (long)MIN_RATE && vi->rate <= (long)MAX_RATE) {
        const int ch = vi->channels, rate = (int)vi->rate;
        std::vector<int16_t> pcm;
        char buf[4096];
        int link = 0, first = -1;
        ok = true;
        for (;;) {
            const long n = ov_read(&vf, buf, sizeof buf, 0, 2, 1, &link);
            if (n == 0) break;
            if (n < 0) { if (n == OV_HOLE) continue; ok = false; break; }   // a hole in the stream: skip it
            if (first < 0) first = link;
            if (link != first || pcm.size() * 2 + (size_t)n > MAX_BYTES) { ok = false; break; }   // chained streams: no
            for (long i = 0; i + 1 < n; i += 2) pcm.push_back((int16_t)(uint16_t)((uint8_t)buf[i] | ((uint8_t)buf[i + 1] << 8)));
        }
        if (ok && !pcm.empty()) { out.channels = ch; out.rate = rate; out.samples = std::move(pcm); }
        else ok = false;
    }
    ov_clear(&vf);
    return ok;
}

int id_for(UiSound s) {
    switch (s) {
    case UiSound::FocusChange: return CURSOR;
    case UiSound::Click: return OK;
    case UiSound::Back: return CANCEL;
    case UiSound::ClickError: return ERROR;
    case UiSound::FocusError: return ERROR;
    default: return 0;
    }
}

bool dpad_echo(UiSound s, unsigned raw, unsigned nav) { return s == UiSound::ClickError && (raw & nav & 15u) != 0; }
bool touch_echo(UiSound s, bool touch) { return touch && s == UiSound::FocusChange; }

void Bank::load(const ff7l::Paths &p, const std::string &profile) {
    if (ff7l::shutdown_requested()) return;   // M4b-R25: the set stays as it was
    const long long stamp = profile.empty() ? -1 : ff7l::mtime_ms(profile);
    const std::string fmt = p.game() + "/data/sound/audio.fmt", dat = p.game() + "/data/sound/audio.dat";
    const bool have_game = ff7l::is_file(fmt) && ff7l::is_file(dat);   // :57
    const std::map<int, std::string> modded = mod_sounds(profile, p.cache("modfiles"));
    std::map<int, Pcm> set;
    for (int id : USED) {
        if (ff7l::shutdown_requested()) return;   // M4b-R25: a set cut short is not kept
        if (set.count(id)) continue;   // OK == CURSOR
        Pcm pcm;
        const auto m = modded.find(id);
        if (m != modded.end()) {
            if (decode_ogg(m->second, pcm)) { ff7l::log("sfx: sound %d: %s", id, m->second.c_str()); set[id] = std::move(pcm); continue; }
            ff7l::log("sfx: %s is not a usable .ogg: the game's sound %d", m->second.c_str(), id);
        }
        if (have_game && decode_stock(fmt, dat, id, pcm)) set[id] = std::move(pcm);
    }
    std::lock_guard<std::mutex> lk(mu_);
    pcm_ = std::move(set);
    stamp_ = stamp;
    ready_.store(true);
}

const Pcm *Bank::get(int id) const {
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = pcm_.find(id);
    return it == pcm_.end() ? nullptr : &it->second;
}

std::vector<std::pair<int, Pcm>> Bank::snapshot(long long *stamp) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (stamp) *stamp = stamp_;
    return std::vector<std::pair<int, Pcm>>(pcm_.begin(), pcm_.end());
}

long long Bank::profile_stamp() const {
    std::lock_guard<std::mutex> lk(mu_);
    return stamp_;
}

bool Bank::allow(int id, long long now_ms) {
    if (id != CURSOR) return true;
    std::lock_guard<std::mutex> lk(mu_);
    if (has_last_ && now_ms - last_cursor_ < 45) return false;
    has_last_ = true;
    last_cursor_ = now_ms;
    return true;
}

}  // namespace Sfx
