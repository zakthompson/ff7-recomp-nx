// test_sfx.cpp: Task 10 of M4b: Sfx (Sfx.java: audio.fmt/audio.dat MS-ADPCM, the mods' sfx/<id>.ogg, the 45 ms cursor
// debounce) and NxAudioPlayer's gating (the Mac build of nx_audio_player.cpp has no audren behind it: the order of
// the teardown on the console is checked by reading, tests/nx/test_exit_path_guard.py and the link).
#include "check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <vorbis/vorbisenc.h>

#include "cancel.hpp"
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
// the ADPCM extra: samples per block, the pair count, the pairs; padded to cbSize 32 (7 pairs: 2 + 2 + 28 bytes)
static std::string coefs(std::initializer_list<std::pair<int, int>> c) {
    std::string x;
    le16(x, 4);   // samples per block
    le16(x, (unsigned)c.size());
    for (auto &p : c) { le16(x, (unsigned)p.first & 0xFFFF); le16(x, (unsigned)p.second & 0xFFFF); }
    return x;
}
static std::string coefs7() { return coefs({{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}}); }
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
    // entry 4: PCM after an ADPCM entry with a cbSize of 32, so the walk must skip `+ cb` to reach it
    std::string pcm2;
    for (int i = 0; i < 4; i++) le16(pcm2, (unsigned)(1000 + i));
    put(s.fmt, entry(16, 0, 1, 1, 22050, 2, "") + empty_entry() +
               entry((uint32_t)blk.size(), 16, 2, 1, 11025, 11, coefs7()) + entry(8, 27, 1, 1, 8000, 2, ""));
    put(s.dat, pcm + blk + pcm2);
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
    CHECK(Sfx::decode_stock(s.fmt, s.dat, 4, p));    // after entry 3's 32 extra bytes
    CHECK_EQ(p.rate, 8000);
    CHECK(p.samples == (std::vector<int16_t>{1000, 1001, 1002, 1003}));
    CHECK(!Sfx::decode_stock(s.fmt, s.dat, 5, p));   // past the end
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
    put(td.at("rate1.fmt"), entry(16, 0, 1, 1, 7999, 2, ""));     // outside 8000..192000 Hz
    CHECK(!Sfx::decode_stock(td.at("rate1.fmt"), td.at("dat"), 1, p));
    put(td.at("rate2.fmt"), entry(16, 0, 1, 1, 192001, 2, ""));
    CHECK(!Sfx::decode_stock(td.at("rate2.fmt"), td.at("dat"), 1, p));
    put(td.at("one.fmt"), entry(1, 0, 1, 1, 22050, 2, ""));       // one byte of PCM: no samples
    CHECK(!Sfx::decode_stock(td.at("one.fmt"), td.at("dat"), 1, p));
    put(td.at("nocoef.fmt"), entry(11, 0, 2, 1, 22050, 11, coefs({})));   // ADPCM with no coefficients
    CHECK(!Sfx::decode_stock(td.at("nocoef.fmt"), td.at("dat"), 1, p));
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
    auto m = Sfx::mod_sounds(ModOverlay(prof, td.at("cache/modfiles")));
    CHECK_EQ(m.size(), (size_t)1);
    CHECK_EQ(m.count(4), (size_t)1);
    CHECK_EQ(read_file(m[4]), "twelve");
    // a mod with only sfx/1.ogg maps 1
    TempDir td2;
    prof = make_profile(td2, {{"sfx/1.ogg", "one"}});
    m = Sfx::mod_sounds(ModOverlay(prof, td2.at("cache/modfiles")));
    CHECK_EQ(m.size(), (size_t)1);
    CHECK_EQ(read_file(m[1]), "one");
    // the mapping wins over the same id's own file; a section's second key does not replace the first
    TempDir td3;
    prof = make_profile(td3, {{"sfx/config.toml", "[\"3\"]\nsequential = [ 7 ]\nshuffle = [ 8 ]\n[ other ]\nshuffle = [ 1 ]\n"},
                              {"sfx/7.ogg", "seven"}, {"sfx/3.ogg", "three"}, {"sfx/8.ogg", "eight"}});
    m = Sfx::mod_sounds(ModOverlay(prof, td3.at("cache/modfiles")));
    CHECK_EQ(read_file(m[3]), "seven");
    CHECK_EQ(m.count(1), (size_t)0);
    // a line over 256 characters is skipped (never reaches std::regex); the lines around it still count
    TempDir td4;
    prof = make_profile(td4, {{"sfx/config.toml", "[3]\n" + std::string(100000, ' ') + "shuffle = [ 9 ]\nsequential = [ 7 ]\n"},
                              {"sfx/9.ogg", "nine"}, {"sfx/7.ogg", "seven"}});
    m = Sfx::mod_sounds(ModOverlay(prof, td4.at("cache/modfiles")));
    CHECK_EQ(read_file(m[3]), "seven");
    // an empty profile name maps nothing; so does a profile that is not there
    CHECK(Sfx::mod_sounds(ModOverlay("", td.at("cache/modfiles"))).empty());
    CHECK(Sfx::mod_sounds(ModOverlay(td.at("mods/none.xml"), td.at("cache/modfiles"))).empty());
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

// The D-pad's raw-button error (Task 14's fix): one D-pad press is BUTTON_DOWN and BUTTON_NAV_DOWN in the same frame;
// borealis plays SOUND_CLICK_ERROR for the raw one (no action) before the twin's focus sound
TEST(dpad_echo_rule) {
    using Sfx::UiSound;
    CHECK(Sfx::dpad_echo(UiSound::ClickError, Sfx::DIR_DOWN, Sfx::DIR_DOWN));
    CHECK(Sfx::dpad_echo(UiSound::ClickError, Sfx::DIR_UP | Sfx::DIR_LEFT, Sfx::DIR_LEFT));
    CHECK(!Sfx::dpad_echo(UiSound::ClickError, 0, 0));                        // a button with no action: the error stays
    CHECK(!Sfx::dpad_echo(UiSound::ClickError, 0, Sfx::DIR_DOWN));            // the stick: no raw button, no echo
    CHECK(!Sfx::dpad_echo(UiSound::ClickError, Sfx::DIR_DOWN, 0));            // a raw direction alone (half Joy-Con)
    CHECK(!Sfx::dpad_echo(UiSound::ClickError, Sfx::DIR_DOWN, Sfx::DIR_UP));
    CHECK(!Sfx::dpad_echo(UiSound::FocusError, Sfx::DIR_DOWN, Sfx::DIR_DOWN));   // the end of a list stays audible
    CHECK(!Sfx::dpad_echo(UiSound::FocusChange, Sfx::DIR_DOWN, Sfx::DIR_DOWN));
    CHECK_EQ(Sfx::id_for(UiSound::FocusError), 3);
}

// Q-M4b-4 F1: a touch tap is SOUND_FOCUS_CHANGE at the press (the tap recognizer's UNSURE state) and SOUND_CLICK at the
// release, both the cursor id: the console played it twice. The Java plays the cursor only for a D-pad move
// (cursorOnFocus) and OK for the click: under touch, the focus sound is the tap's echo
TEST(touch_echo_rule) {
    using Sfx::UiSound;
    CHECK(Sfx::touch_echo(UiSound::FocusChange, true));
    CHECK(!Sfx::touch_echo(UiSound::FocusChange, false));     // a D-pad or stick move: the chime
    CHECK(!Sfx::touch_echo(UiSound::Click, true));            // the tap's release: its one sound
    CHECK(!Sfx::touch_echo(UiSound::Back, true));
    CHECK(!Sfx::touch_echo(UiSound::ClickError, true));
    CHECK(!Sfx::touch_echo(UiSound::FocusError, true));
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

// Task 16: LauncherActivity.loadSounds (:224): the set is kept while it is ready and made from profile.xml as it is now;
// a load stops at shutdown_requested (M4b-R25), leaving the set as it was
TEST(bank_matches_profile_stamp) {
    TempDir td;
    Paths p{td.path()};
    const std::string prof = p.mods() + "/profile.xml";
    Sfx::Bank b;
    CHECK(!b.matches(-1));                 // nothing loaded yet: load
    b.load(p, prof);                       // no profile.xml: no mods' sounds, the stamp of a missing file
    CHECK(b.matches(mtime_ms(prof)));
    put(prof, "<Profile Language=\"en\">\n</Profile>\n");
    CHECK(!b.matches(mtime_ms(prof)));     // the mods changed: a new set
    b.load(p, prof);
    CHECK(b.matches(mtime_ms(prof)));
    CHECK(!b.matches(mtime_ms(prof) + 1000));
    Sfx::Bank late;
    request_shutdown();
    late.load(p, prof);
    reset_shutdown_for_tests();
    CHECK(!late.ready());
    CHECK(!late.matches(mtime_ms(prof)));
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

// The player with the launcher's D-pad probe: a D-pad step plays the chime only; the end of a list and an unused button
// still play the error
TEST(audio_player_dpad_echo) {
    TempDir td;
    Paths p{td.path()};
    put(p.mods() + "/m/sfx/1.ogg", make_ogg(2205, 22050));
    put(p.mods() + "/m/sfx/3.ogg", make_ogg(2205, 22050));
    put(p.mods() + "/profile.xml", "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    Sfx::Bank bank;
    bank.load(p, p.mods() + "/profile.xml");
    NxAudioPlayer pl(bank);
    long long now = 1000;
    pl.set_clock_for_tests([&now]() { return now; });
    unsigned raw = 0, nav = 0;
    CHECK(pl.play(brls::SOUND_CLICK_ERROR));          // no probe: as before
    pl.set_dpad_probe([&](unsigned *r, unsigned *n) { *r = raw; *n = nav; });
    raw = nav = Sfx::DIR_DOWN;                        // D-pad down held: BUTTON_DOWN and BUTTON_NAV_DOWN
    CHECK(!pl.play(brls::SOUND_CLICK_ERROR));         // the raw button's echo: silent
    CHECK(pl.play(brls::SOUND_FOCUS_CHANGE));         // the chime
    now += 100;
    CHECK(pl.play(brls::SOUND_FOCUS_ERROR));          // at the end of the list: the error
    raw = nav = 0;
    CHECK(pl.play(brls::SOUND_CLICK_ERROR));          // X with no action, no D-pad: the error
}

// The player with the launcher's touch probe: a tap on a row plays one sound (the click at the release), a D-pad move
// still plays the chime
TEST(audio_player_touch_tap) {
    TempDir td;
    Paths p{td.path()};
    put(p.mods() + "/m/sfx/1.ogg", make_ogg(2205, 22050));
    put(p.mods() + "/profile.xml", "<Profile Language=\"en\">\n  <Mod Path=\"m\"/>\n</Profile>\n");
    Sfx::Bank bank;
    bank.load(p, p.mods() + "/profile.xml");
    NxAudioPlayer pl(bank);
    long long now = 1000;
    pl.set_clock_for_tests([&now]() { return now; });
    bool touch = true;
    CHECK(pl.play(brls::SOUND_FOCUS_CHANGE));         // no probe: as before
    now += 100;
    pl.set_touch_probe([&]() { return touch; });
    int played = 0;
    played += pl.play(brls::SOUND_FOCUS_CHANGE);      // the press: the tapped row takes the focus
    now += 120;
    played += pl.play(brls::SOUND_CLICK);             // the release: the row's action
    CHECK_EQ(played, 1);
    now += 100;
    CHECK(pl.play(brls::SOUND_TOUCH));                // a press on nothing to click: its one sound
    touch = false;
    now += 100;
    CHECK(pl.play(brls::SOUND_FOCUS_CHANGE));         // a D-pad move: the chime
}

// The teardown's order, through a recording stand-in for the audren calls (the Mac has none)
struct Rec : NxAudrenOps {
    std::vector<std::string> log;
    bool update_ok = true, remove_ok = true, first_update_fails = false;
    int updates = 0;
    void voice_stop(int v) override { log.push_back("stop" + std::to_string(v)); }
    void voice_drop(int v) override { log.push_back("drop" + std::to_string(v)); }
    bool update() override { log.push_back("update"); updates++; return first_update_fails ? updates != 1 : (update_ok || updates == 1); }   // update_ok=false: the one after the detach fails
    bool pool_detach(int) override { log.push_back("detach"); return true; }
    bool pool_remove(int) override { log.push_back("remove"); return remove_ok; }
    void driver_close() override { log.push_back("audrvClose"); }
    void audren_exit() override { log.push_back("audrenExit"); }
    void free_mem(void *) override { log.push_back("free"); }
};
static std::string joined(const std::vector<std::string> &v) {
    std::string o;
    for (auto &s : v) o += (o.empty() ? "" : ",") + s;
    return o;
}

TEST(teardown_order) {
    Sfx::Bank bank;
    int block;
    Rec r;
    {
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 2, 5, &block);
        pl.close();
        pl.close();   // twice: nothing more
    }
    // stop voices, update, detach, update, remove, then close, exit, and the memory last
    CHECK_EQ(joined(r.log), "stop0,stop1,update,detach,update,remove,drop0,drop1,audrvClose,audrenExit,free");
}

TEST(teardown_never_frees_before_exit) {
    Sfx::Bank bank;
    int block;
    {   // the update after the detach failed: Remove is not even tried, the memory still goes last
        Rec r; r.update_ok = false;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.close();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,drop0,audrvClose,audrenExit,free");
    }
    {   // Remove refused: the same
        Rec r; r.remove_ok = false;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.close();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,remove,drop0,audrvClose,audrenExit,free");
    }
}

TEST(rebuild_frees_only_when_detached) {
    Sfx::Bank bank;
    int block;
    {   // Remove succeeded after the update: freed at once (audren stays open)
        Rec r;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.retire_pool_for_tests();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,remove,drop0,free");
    }
    {   // not proven detached: kept, and freed after audrenExit with the rest
        Rec r; r.remove_ok = false;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.retire_pool_for_tests();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,remove,drop0");
        pl.close();
        CHECK_EQ(r.log.back(), "free");
        CHECK_EQ(r.log[r.log.size() - 2], "audrenExit");
    }
    {   // the first update (after the stops) failed, the second succeeded: Remove proves local state only, no free yet
        Rec r; r.first_update_fails = true;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.retire_pool_for_tests();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,drop0");
        pl.close();
        CHECK_EQ(r.log[r.log.size() - 2], "audrenExit");
        CHECK_EQ(r.log.back(), "free");
    }
    {   // the update failed: the same
        Rec r; r.update_ok = false;
        NxAudioPlayer pl(bank);
        pl.seed_for_tests(&r, 1, 0, &block);
        pl.retire_pool_for_tests();
        CHECK_EQ(joined(r.log), "stop0,update,detach,update,drop0");
        pl.close();
        CHECK_EQ(r.log.back(), "free");
    }
}
