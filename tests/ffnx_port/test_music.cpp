// test_music.cpp - FFNx's music file lookup with the game's data/music_ogg as the fallback (src/ffnx_port/include/
// ff7r_music.h, used by NxAudioEngine::getFilenameFullPath through patches/ffnx/nx-0017): a track under
// external_music_path plays from there as before; a track missing there plays the game's data/music_ogg copy (a music
// mod on its "Original" option, or one that replaces only some tracks); the log says so once per track.
// Built and run by tools/test_ffnx_abi.sh.
#include "ff7r_music.h"
#include <cstdio>
#include <set>
#include <string>
#include <vector>

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECK_STR(a, b) do { std::string a_ = (a), b_ = (b); if (a_ != b_) { \
    std::fprintf(stderr, "FAIL %s:%d: %s == %s (\"%s\" vs \"%s\")\n", __FILE__, __LINE__, #a, #b, a_.c_str(), b_.c_str()); g_fail++; } } while (0)

namespace {
using namespace ff7r_music;

// audio.cpp's namespace-scope NoteOnce tables are constant-initialised: no guard, no constructor, no destructor
[[maybe_unused]] constexpr NoteOnce k_constant_init{};

// The files the game folder shows FFNx (the mod overlay included), and every path FFNx asked about, in order.
struct Disk {
    std::set<std::string> files;
    std::vector<std::string> asked;
    bool operator()(const char *p) { asked.push_back(p); return files.count(p) != 0; }
};

const char *B = "sdmc:/ff7-recomp-nx/game";
const std::vector<std::string> OGG{"ogg"};

// Arranged Soundtrack on, its option on Arranged: the mod's Music folder supplies music/vgmstream/aseri.ogg. Played from
// there, data/music_ogg never asked about (no change when the file exists under external_music_path).
void test_found_under_path() {
    Disk d;
    d.files = {std::string(B) + "/music/vgmstream/aseri.ogg", std::string(B) + "/data/music_ogg/aseri.ogg"};
    char out[260];
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "aseri", OGG, d) == Found::PATH);
    CHECK_STR(out, std::string(B) + "/music/vgmstream/aseri.ogg");
    CHECK(d.asked.size() == 1);
}

// Its option on Original: the Music folder is off, music/vgmstream does not exist on the rerelease. The game's copy.
void test_original_option_falls_back() {
    Disk d;
    d.files = {std::string(B) + "/data/music_ogg/makoro.ogg"};
    char out[260];
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "makoro", OGG, d) == Found::GAME_COPY);
    CHECK_STR(out, std::string(B) + "/data/music_ogg/makoro.ogg");
    CHECK(d.asked.size() == 2);
    CHECK_STR(d.asked[0], std::string(B) + "/music/vgmstream/makoro.ogg");
}

// A mod that replaces some tracks: its own where it has one, the game's for the rest.
void test_partial_mod() {
    Disk d;
    d.files = {std::string(B) + "/music/vgmstream/tifa.ogg", std::string(B) + "/data/music_ogg/tifa.ogg",
               std::string(B) + "/data/music_ogg/barret.ogg"};
    char out[260];
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "tifa", OGG, d) == Found::PATH);
    CHECK_STR(out, std::string(B) + "/music/vgmstream/tifa.ogg");
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "barret", OGG, d) == Found::GAME_COPY);
    CHECK_STR(out, std::string(B) + "/data/music_ogg/barret.ogg");
}

// In neither (FFNx's name variants, field_md1stin, bat_123, ...): NONE, out back at the last path under
// external_music_path, as FFNx left it.
void test_neither() {
    Disk d;
    char out[260];
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "field_md1stin", OGG, d) == Found::NONE);
    CHECK_STR(out, std::string(B) + "/music/vgmstream/field_md1stin.ogg");
    CHECK(d.asked.size() == 2);
}

// external_music_path is the game's folder already (FFNx's default on the rerelease, FFNx.toml leaving it empty): one
// lookup, no second try of the same folder; any spelling of it.
void test_no_fallback_from_the_game_folder() {
    for (const char *p : {"data/music_ogg", "data\\music_ogg", "./data/music_ogg/", "DATA/Music_OGG"}) {
        Disk d;
        char out[260];
        CHECK(resolve(out, sizeof out, B, p, "pre", OGG, d) == Found::NONE);
        CHECK(d.asked.size() == 1);
    }
    CHECK(same_dir("data/music_ogg", "data/music_ogg"));
    CHECK(!same_dir("data/music", "data/music_ogg"));
    CHECK(!same_dir("music/vgmstream", "data/music_ogg"));
}

// Each of external_music_ext, in order, under the path, then in data/music_ogg; ogg last there when the mod's list lacks
// it (the game's copies are ogg).
void test_extensions() {
    Disk d;
    d.files = {std::string(B) + "/data/music_ogg/ta.ogg"};
    char out[260];
    const std::vector<std::string> exts{"flac", "mp3"};
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "ta", exts, d) == Found::GAME_COPY);
    CHECK_STR(out, std::string(B) + "/data/music_ogg/ta.ogg");
    const std::vector<std::string> want{std::string(B) + "/music/vgmstream/ta.flac", std::string(B) + "/music/vgmstream/ta.mp3",
                                        std::string(B) + "/data/music_ogg/ta.flac", std::string(B) + "/data/music_ogg/ta.mp3",
                                        std::string(B) + "/data/music_ogg/ta.ogg"};
    CHECK(d.asked == want);

    Disk e;   // ogg in the list: not tried twice
    const std::vector<std::string> with_ogg{"OGG", "flac"};
    CHECK(resolve(out, sizeof out, B, "music/vgmstream", "ta", with_ogg, e) == Found::NONE);
    CHECK(e.asked.size() == 4);
}

// Once per track, whatever the case the name comes in ("PRE" from the game, "pre" from FFNx's play path).
void test_note_once() {
    static NoteOnce once;   // as the patch keeps it: a namespace-scope object, constant-initialised
    CHECK(once.first("aseri"));
    CHECK(!once.first("aseri"));
    CHECK(!once.first("ASERI"));
    CHECK(once.first("aseri2"));
    CHECK(once.first("PRE"));
    CHECK(!once.first("pre"));
    const std::string longer(100, 'x');
    CHECK(once.first(longer.c_str()));
    CHECK(!once.first(longer.c_str()));
    CHECK(!once.first((longer + "y").c_str()));   // past LEN - 1 characters names compare on those

    NoteOnce full;
    char name[16];
    for (int i = 0; i < NoteOnce::MAX; i++) {
        std::snprintf(name, sizeof name, "t%d", i);
        CHECK(full.first(name));
    }
    CHECK(!full.first("t0"));
    CHECK(full.first("more"));   // a full table says yes every time
    CHECK(full.first("more"));
}

}  // namespace

int main() {
    test_found_under_path();
    test_original_option_falls_back();
    test_partial_mod();
    test_neither();
    test_no_fallback_from_the_game_folder();
    test_extensions();
    test_note_once();
    if (g_fail) { std::fprintf(stderr, "test_music: %d failure(s)\n", g_fail); return 1; }
    std::printf("test_music: ok\n");
    return 0;
}
