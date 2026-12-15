// ff7r_music.h - FF7Recomp nx (nx-0017): a music track missing from external_music_path plays the game's own copy in
// data/music_ogg. Header only, no FFNx or Windows headers (tests/ffnx_port/test_music.cpp).
//
// On the 2026 rerelease FFNx always plays the music itself (common.cpp: use_external_music = true for af3dn.p) from
// external_music_path, which is data/music_ogg when FFNx.toml leaves it empty: the game's own 94 tracks. A music mod's
// <FFNxConfig> sets external_music_path = "music/vgmstream", and the mod's Music folder supplies music/vgmstream/*.ogg
// through the mod overlay (ffnx_stat -> the game's path mapping). The launcher writes a mod's FFNxConfig keys whatever
// its options say, so "[Tsunamods] Arranged Soundtrack" with its option on Original (its Music folder off) left FFNx
// looking in music/vgmstream, which the rerelease does not have: every track missing, no music. On PC that folder
// holds the 1998 soundtrack, so it works there.
// resolve() keeps FFNx's lookup (each of external_music_ext under external_music_path, first found wins) and, when
// none is found, tries the same name in data/music_ogg (each extension again, then ogg, the game's own). That also
// covers music mods that replace only some tracks. No fallback when external_music_path is data/music_ogg already.
// NoteOnce keeps the names already logged, so the log says it once per track rather than per play: a fixed table,
// constant-initialised and trivially destructible (no static constructor or destructor on the console's exit path).
#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace ff7r_music {

constexpr const char *GAME_MUSIC_DIR = "data/music_ogg";

enum class Found { PATH, GAME_COPY, NONE };   // under external_music_path, in data/music_ogg, in neither

inline char fold(char c) { return c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

// a and b name the same folder of the game: '\' and '/' alike, case ignored (the game's path mapping ignores it), a
// leading "./" and trailing separators dropped
inline bool same_dir(const char *a, const char *b)
{
    auto trim = [](const char *s, size_t *n) {
        while (s[0] == '.' && (s[1] == '/' || s[1] == '\\')) s += 2;
        *n = std::strlen(s);
        while (*n > 0 && (s[*n - 1] == '/' || s[*n - 1] == '\\')) --*n;
        return s;
    };
    size_t na, nb;
    a = trim(a, &na);
    b = trim(b, &nb);
    if (na != nb) return false;
    for (size_t i = 0; i < na; i++)
        if (fold(a[i]) != fold(b[i])) return false;
    return true;
}

// FFNx's NxAudioEngine::getFilenameFullPath for music: out gets "<basedir>/<music_path>/<key>.<ext>" for the first
// extension that exists, as before; else "<basedir>/data/music_ogg/<key>.<ext>" (exts, then ogg) for the first that
// exists. NONE leaves out at the last path tried under music_path (what FFNx left there). exists(path) is FFNx's
// fileExists, which sees the mod overlay.
template <class Exists>
Found resolve(char *out, size_t n, const char *basedir, const char *music_path, const char *key,
              const std::vector<std::string> &exts, Exists &&exists)
{
    for (const std::string &e : exts) {
        std::snprintf(out, n, "%s/%s/%s.%s", basedir, music_path, key, e.c_str());
        if (exists(out)) return Found::PATH;
    }
    if (same_dir(music_path, GAME_MUSIC_DIR)) return Found::NONE;
    const std::string tried(!exts.empty() && n > 0 ? out : "");
    std::vector<std::string> game_exts(exts);
    bool has_ogg = false;
    for (const std::string &e : exts) has_ogg = has_ogg || same_dir(e.c_str(), "ogg");
    if (!has_ogg) game_exts.push_back("ogg");
    for (const std::string &e : game_exts) {
        std::snprintf(out, n, "%s/%s/%s.%s", basedir, GAME_MUSIC_DIR, key, e.c_str());
        if (exists(out)) return Found::GAME_COPY;
    }
    if (n > 0) std::snprintf(out, n, "%s", tried.c_str());
    return Found::NONE;
}

// The names already logged (case ignored: the game asks for "PRE", FFNx's play path for "pre"). first() is true once
// per name; names past LEN - 1 characters compare on those. A full table says yes every time: more lines, never none.
struct NoteOnce {
    static constexpr int MAX = 128, LEN = 64;
    char names[MAX][LEN] = {};
    int count = 0;

    bool first(const char *name)
    {
        for (int i = 0; i < count; i++) {
            int k = 0;
            while (k < LEN - 1 && name[k] && fold(name[k]) == fold(names[i][k])) k++;
            if (k == LEN - 1 || (!name[k] && !names[i][k])) return false;
        }
        if (count == MAX) return true;
        std::snprintf(names[count++], LEN, "%s", name);
        return true;
    }
};
static_assert(std::is_trivially_destructible<NoteOnce>::value, "NoteOnce: no destructor on the exit path");

}  // namespace ff7r_music
