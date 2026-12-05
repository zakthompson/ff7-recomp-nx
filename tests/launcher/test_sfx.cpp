// test_sfx.cpp: Task 10 of M4b: Sfx (Sfx.java: audio.fmt/audio.dat MS-ADPCM, the mods' sfx/<id>.ogg, the 45 ms cursor
// debounce) and NxAudioPlayer's gating (the Mac build of nx_audio_player.cpp has no audren behind it: the order of
// the teardown on the console is checked by reading, tests/nx/test_exit_path_guard.py and the link).
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <vorbis/vorbisenc.h>

#include "fsutil.hpp"
#include "paths.hpp"
#include "profile_xml.hpp"
#include "sfx.hpp"
#include "ui/nx_audio_player.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static void put(const std::string &p, const std::string &text) {
    std::string e;
    CHECK(write_atomic(p, text, &e));
}
static void le16(std::string &s, unsigned v) { s += char(v & 255); s += char((v >> 8) & 255); }
static void le32(std::string &s, uint32_t v) { le16(s, v & 0xFFFF); le16(s, v >> 16); }

// one audio.fmt entry (Sfx.java's header): length, offset, 16 bytes up to the WAVEFORMATEX, then cbSize extra bytes
static std::string entry(uint32_t len, uint32_t off, unsigned tag, unsigned ch, uint32_t rate, unsigned align,
                         const std::string &extra) {
    std::string e;
    le32(e, len); le32(e, off);
    e.append(16, '\0');
    le16(e, tag); le16(e, ch); le32(e, rate); le32(e, rate * 2); le16(e, align); le16(e, 16);
    le16(e, (unsigned)extra.size());
    e += extra;
    return e;
}
static std::string empty_entry() { return entry(0, 0, 0, 0, 0, 0, ""); }
static std::string coefs(std::initializer_list<std::pair<int, int>> c) {
    std::string x;
    le16(x, 4);   // samples per block
    le16(x, (unsigned)c.size());
    for (auto &p : c) { le16(x, (unsigned)p.first & 0xFFFF); le16(x, (unsigned)p.second & 0xFFFF); }
    return x;
}
// the one ADPCM mono block of adpcm_ramp: predictor 0, delta 16, s1 = s2 = 0, nibbles all 1
static std::string ramp_block() {
    std::string b;
    b += char(0); le16(b, 16); le16(b, 0); le16(b, 0);
    b += std::string(4, char(0x11));
    return b;
}

TEST(adpcm_ramp) {
    const std::string b = ramp_block();
    auto out = Sfx::adpcm(reinterpret_cast<const uint8_t *>(b.data()), b.size(), 1, 11, {256}, {0});
    CHECK(out == (std::vector<int16_t>{0, 0, 16, 32, 48, 64, 80, 96, 112, 128}));
}

TEST(adpcm_clamp) {
    std::string b;
    b += char(0); le16(b, 30000); le16(b, 30000); le16(b, 30000);
    b += std::string(4, char(0x77));   // +7 * 30000 saturates
    auto out = Sfx::adpcm(reinterpret_cast<const uint8_t *>(b.data()), b.size(), 1, 11, {256}, {0});
    CHECK_EQ(out.size(), (size_t)10);
    CHECK_EQ(out[2], (int16_t)32767);
    CHECK_EQ(out[3], (int16_t)32767);
    // negative side
    b.assign(1, char(0)); le16(b, 30000); le16(b, 0); le16(b, 0);
    b += std::string(4, char(0x88));
    out = Sfx::adpcm(reinterpret_cast<const uint8_t *>(b.data()), b.size(), 1, 11, {256}, {0});
    CHECK_EQ(out[2], (int16_t)-32768);
    // no coefficients: nothing decodes (the Java threw)
    CHECK(Sfx::adpcm(reinterpret_cast<const uint8_t *>(b.data()), b.size(), 1, 11, {}, {}).empty());
}

// audio.fmt + audio.dat of the fmt_walk test: 1 PCM (16 bytes at 0), 2 empty, 3 ADPCM (the ramp block)
struct Stock {
    std::string fmt, dat;
};
static Stock make_stock(const TempDir &td) {
    std::string pcm;
    for (int i = 0; i < 8; i++) le16(pcm, (unsigned)(i * 100 - 300) & 0xFFFF);
    const std::string blk = ramp_block();
    Stock s;
    s.fmt = td.at("audio.fmt");
    s.dat = td.at("audio.dat");
    put(s.fmt, entry(16, 0, 1, 1, 22050, 2, "") + empty_entry() + entry((uint32_t)blk.size(), 16, 2, 1, 11025, 11, coefs({{256, 0}})));
    put(s.dat, pcm + blk);
    return s;
}

TEST(fmt_walk) {
    TempDir td;
    const Stock s = make_stock(td);
    Sfx::Pcm p;
    CHECK(Sfx::decode_stock(s.fmt, s.dat, 3, p));   // entry 3 sits at 42 + 42 + 0
    CHECK_EQ(p.channels, 1);
    CHECK_EQ(p.rate, 11025);
    CHECK(p.samples == (std::vector<int16_t>{0, 0, 16, 32, 48, 64, 80, 96, 112, 128}));
    CHECK(!Sfx::decode_stock(s.fmt, s.dat, 2, p));   // an empty slot
    CHECK(!Sfx::decode_stock(s.fmt, s.dat, 4, p));   // past the end
    CHECK(!Sfx::decode_stock(s.fmt, s.dat, 0, p));
    CHECK(!Sfx::decode_stock(td.at("none.fmt"), s.dat, 1, p));
}

TEST(pcm_passthrough) {
    TempDir td;
    const Stock s = make_stock(td);
    Sfx::Pcm p;
    CHECK(Sfx::decode_stock(s.fmt, s.dat, 1, p));
    CHECK_EQ(p.rate, 22050);
    CHECK(p.samples == (std::vector<int16_t>{-300, -200, -100, 0, 100, 200, 300, 400}));
}

TEST(rejects) {
    TempDir td;
    Sfx::Pcm p;
    put(td.at("dat"), std::string(32, 'x'));
    put(td.at("ch3.fmt"), entry(16, 0, 1, 3, 22050, 2, ""));
    CHECK(!Sfx::decode_stock(td.at("ch3.fmt"), td.at("dat"), 1, p));
    put(td.at("rate0.fmt"), entry(16, 0, 1, 1, 0, 2, ""));
    CHECK(!Sfx::decode_stock(td.at("rate0.fmt"), td.at("dat"), 1, p));
    put(td.at("big.fmt"), entry((8u << 20) + 1, 0, 1, 1, 22050, 2, ""));
    CHECK(!Sfx::decode_stock(td.at("big.fmt"), td.at("dat"), 1, p));
    put(td.at("short.fmt"), entry(16, 24, 1, 1, 22050, 2, ""));   // the data runs past the end of audio.dat
    CHECK(!Sfx::decode_stock(td.at("short.fmt"), td.at("dat"), 1, p));
    put(td.at("tag.fmt"), entry(16, 0, 7, 1, 22050, 2, ""));      // a codec this does not know
    CHECK(!Sfx::decode_stock(td.at("tag.fmt"), td.at("dat"), 1, p));
}

// a mod folder under mods/, enabled by a profile.xml
static std::string make_profile(const TempDir &td, const std::vector<std::pair<std::string, std::string>> &files) {
    for (auto &f : files) put(td.at("mods/m/" + f.first), f.second);
    const std::string prof = td.at("mods/profile.xml");
    put(prof, "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    return prof;
}

TEST(mod_sounds_config) {
    TempDir td;
    std::string prof = make_profile(td, {{"sfx/config.toml", "[4]\nshuffle = [ 12, 13 ]\n"}, {"sfx/12.ogg", "twelve"}});
    auto m = Sfx::mod_sounds(prof, td.at("cache/modfiles"));
    CHECK_EQ(m.size(), (size_t)1);
    CHECK_EQ(m.count(4), (size_t)1);
    CHECK_EQ(read_file(m[4]), "twelve");
    // a mod with only sfx/1.ogg maps 1
    TempDir td2;
    prof = make_profile(td2, {{"sfx/1.ogg", "one"}});
    m = Sfx::mod_sounds(prof, td2.at("cache/modfiles"));
    CHECK_EQ(m.size(), (size_t)1);
    CHECK_EQ(read_file(m[1]), "one");
    // the mapping wins over the same id's own file; a section's second key does not replace the first
    TempDir td3;
    prof = make_profile(td3, {{"sfx/config.toml", "[\"3\"]\nsequential = [ 7 ]\nshuffle = [ 8 ]\n[ other ]\nshuffle = [ 1 ]\n"},
                              {"sfx/7.ogg", "seven"}, {"sfx/3.ogg", "three"}, {"sfx/8.ogg", "eight"}});
    m = Sfx::mod_sounds(prof, td3.at("cache/modfiles"));
    CHECK_EQ(read_file(m[3]), "seven");
    CHECK_EQ(m.count(1), (size_t)0);
    // an empty profile name maps nothing; so does a profile that is not there
    CHECK(Sfx::mod_sounds("", td.at("cache/modfiles")).empty());
    CHECK(Sfx::mod_sounds(td.at("mods/none.xml"), td.at("cache/modfiles")).empty());
}

// a mono Vorbis stream of `n` samples (a 440 Hz tone), by vorbisenc
static std::string make_ogg(int n, int rate) {
    std::string out;
    vorbis_info vi; vorbis_info_init(&vi);
    CHECK_EQ(vorbis_encode_init_vbr(&vi, 1, rate, 0.4f), 0);
    vorbis_comment vc; vorbis_comment_init(&vc);
    vorbis_dsp_state vd; vorbis_analysis_init(&vd, &vi);
    vorbis_block vb; vorbis_block_init(&vd, &vb);
    ogg_stream_state os; ogg_stream_init(&os, 7);
    auto flush = [&](bool pages) {
        ogg_page og;
        while (pages ? ogg_stream_pageout(&os, &og) : ogg_stream_flush(&os, &og)) {
            out.append(reinterpret_cast<char *>(og.header), (size_t)og.header_len);
            out.append(reinterpret_cast<char *>(og.body), (size_t)og.body_len);
        }
    };
    ogg_packet h1, h2, h3;
    vorbis_analysis_headerout(&vd, &vc, &h1, &h2, &h3);
    ogg_stream_packetin(&os, &h1); ogg_stream_packetin(&os, &h2); ogg_stream_packetin(&os, &h3);
    flush(false);
    for (int done = 0; done <= n;) {
        const int k = std::min(1024, n - done);
        float **buf = vorbis_analysis_buffer(&vd, 1024);
        for (int i = 0; i < k; i++) buf[0][i] = 0.5f * std::sin(6.2831853f * 440.0f * (float)(done + i) / (float)rate);
        vorbis_analysis_wrote(&vd, k);
        done += k;
        while (vorbis_analysis_blockout(&vd, &vb) == 1) {
            vorbis_analysis(&vb, nullptr);
            vorbis_bitrate_addblock(&vb);
            ogg_packet op;
            while (vorbis_bitrate_flushpacket(&vd, &op)) ogg_stream_packetin(&os, &op);
            flush(true);
        }
        if (k == 0) break;
    }
    ogg_stream_clear(&os); vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); vorbis_comment_clear(&vc); vorbis_info_clear(&vi);
    return out;
}

TEST(ogg_decode) {
    TempDir td;
    put(td.at("a.ogg"), make_ogg(4410, 22050));
    Sfx::Pcm p;
    CHECK(Sfx::decode_ogg(td.at("a.ogg"), p));
    CHECK_EQ(p.rate, 22050);
    CHECK_EQ(p.channels, 1);
    CHECK(p.samples.size() >= 4409 && p.samples.size() <= 4411);
    int peak = 0;
    for (int16_t s : p.samples) peak = std::max(peak, std::abs((int)s));
    CHECK(peak > 8000);   // the tone is there, not silence
    put(td.at("junk.ogg"), "not an ogg file at all");
    CHECK(!Sfx::decode_ogg(td.at("junk.ogg"), p));
    CHECK(!Sfx::decode_ogg(td.at("absent.ogg"), p));
}

TEST(id_for_map) {
    CHECK_EQ(Sfx::id_for(Sfx::UiSound::FocusChange), 1);
    CHECK_EQ(Sfx::id_for(Sfx::UiSound::Click), 1);
    CHECK_EQ(Sfx::id_for(Sfx::UiSound::Back), 4);
    CHECK_EQ(Sfx::id_for(Sfx::UiSound::ClickError), 3);
    CHECK_EQ(Sfx::id_for(Sfx::UiSound::Other), 0);
}

TEST(debounce_cursor) {
    Sfx::Bank b;
    CHECK(b.allow(Sfx::CURSOR, 0));
    CHECK(!b.allow(Sfx::CURSOR, 30));
    CHECK(b.allow(Sfx::CURSOR, 50));    // 50 ms after the last one that played
    CHECK(!b.allow(Sfx::CURSOR, 60));
    CHECK(b.allow(Sfx::ERROR, 60));     // other ids are never debounced
    CHECK(b.allow(Sfx::ERROR, 61));
    CHECK(b.allow(Sfx::CANCEL, 61));
}

// Bank::load: the game's sounds, the mods' first
TEST(bank_load) {
    TempDir td;
    Paths p{td.path()};
    const Stock s = make_stock(td);
    make_dirs(p.game() + "/data/sound");
    CHECK(rename_replace(s.fmt, p.game() + "/data/sound/audio.fmt"));
    CHECK(rename_replace(s.dat, p.game() + "/data/sound/audio.dat"));
    const std::string prof = p.mods() + "/profile.xml";
    put(p.mods() + "/m/sfx/4.ogg", make_ogg(2205, 22050));
    put(prof, "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    Sfx::Bank b;
    CHECK(!b.ready());
    CHECK(b.get(1) == nullptr);
    b.load(p, prof);
    CHECK(b.ready());
    CHECK(b.get(1) != nullptr);       // from audio.dat (PCM)
    CHECK_EQ(b.get(1)->rate, 22050);
    CHECK(b.get(3) != nullptr);       // entry 3: the ADPCM block
    CHECK(b.get(4) != nullptr);       // the mod's file; the game has no entry 4
    CHECK_EQ(b.get(4)->rate, 22050);
    CHECK(b.profile_stamp() >= 0);
    CHECK(b.get(2) == nullptr);       // not one of the menu sounds
    // no game files: the mods' sounds still load
    TempDir td2;
    Paths p2{td2.path()};
    put(p2.mods() + "/m/sfx/1.ogg", make_ogg(2205, 22050));
    put(p2.mods() + "/profile.xml", "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    Sfx::Bank b2;
    b2.load(p2, p2.mods() + "/profile.xml");
    CHECK(b2.get(1) != nullptr);
    CHECK(b2.get(3) == nullptr);
}

// NxAudioPlayer: the settings gate, the debounce and a close that is safe to repeat (the Mac build has no audren)
TEST(audio_player_gating) {
    TempDir td;
    Paths p{td.path()};
    put(p.mods() + "/m/sfx/1.ogg", make_ogg(2205, 22050));
    put(p.mods() + "/profile.xml", "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    Sfx::Bank bank;
    NxAudioPlayer pl(bank);
    long long now = 1000;
    pl.set_clock_for_tests([&now]() { return now; });
    CHECK(!pl.play(brls::SOUND_CLICK));               // the bank is not loaded yet
    bank.load(p, p.mods() + "/profile.xml");
    CHECK(pl.load(brls::SOUND_CLICK));
    CHECK(!pl.load(brls::SOUND_HONK));                // not a menu sound
    CHECK(pl.play(brls::SOUND_CLICK));
    now += 20;
    CHECK(!pl.play(brls::SOUND_FOCUS_CHANGE));        // id 1 again within 45 ms
    now += 40;
    CHECK(pl.play(brls::SOUND_FOCUS_CHANGE));
    pl.set_enabled(false);
    now += 100;
    CHECK(!pl.play(brls::SOUND_CLICK));               // menu_sounds off: nothing plays
    pl.set_enabled(true);
    CHECK(pl.play(brls::SOUND_CLICK));
    CHECK(!pl.play(brls::SOUND_BACK));                // id 4 is not in this bank
    pl.close();
    pl.close();                                       // twice
    now += 100;
    CHECK(!pl.play(brls::SOUND_CLICK));               // closed: silent
    NxAudioPlayer never_opened(bank);
    never_opened.close();                             // never used: safe
}
