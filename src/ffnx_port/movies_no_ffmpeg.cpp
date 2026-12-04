// movies_no_ffmpeg.cpp - FFNx's FFmpeg movie player (video/movies.cpp) and the renderer half of its
// NTSC-J gamut code (video/ntscj.cpp) in a build without FFmpeg (cmake/ffnx.cmake: every build
// but Android's with tools/build_ffmpeg_android.sh run). Those files are not compiled; FFNx's
// renderer, gl and movie glue still reference them. Defined from FFNx's own declarations, so the
// symbols are right on every platform (int64_t is `long` on Linux/Android/the Switch and
// `long long` on macOS).
//
// Ruling M2-R14: what runs without a movie playing -- renderer init (gamut, post-processing
// program, LUTs), FFNx's movie_init, releasing/stopping movie objects (the game does it on mode
// changes and WM_CLOSE) -- does what upstream does when no movie was ever opened, with the colour
// gamut fixed at sRGB: the NTSC-J gamut LUTs are the FFmpeg half's, so enable_ntscj_gamut_mode is
// reported and ignored.
//
// Ruling M2-R16: a movie the game plays (the logos and the opening before the title, field FMVs)
// is skipped: ffmpeg_prepare_movie logs "[ffnx] movie <name> skipped: built without FFmpeg" and
// the movie has no frames, so its first update reports it finished (FFNx's ff7_update_movie_sample
// sets the game's movie_end) and the game goes on as after the last frame. A looping movie (a
// field background) is "playing" until the game stops it: after ffmpeg_loop the updates report a
// frame (with nothing to draw), as a looping movie never ends by itself.
//
// Ruling M3-R8 (platform map A.6): ffmpeg_get_movie_frame() is a synthetic 15 fps clock from
// ffmpeg_prepare_movie (restarted by ffmpeg_loop, 0 after a stop), so a script that polls the frame
// against a threshold, as the field scripts do for a looping movie, no longer stalls. Movies still end
// at once (movie_end) and a looping one still never ends by itself.
//
// If tools/ffnx_link_stubs.py is ever re-run on a census taken without FFmpeg, it will list
// these again: drop them from its output.
#include <cstdio>
#include "movie_stub_clock.h"
#include "renderer.h"
#include "cfg.h"
#include "log.h"
#include "video/movies.h"
#include "video/ntscj.h"

// The time the quick menu has held the game (src/ffnx_port/quickmenu.cpp; weak: 0 without it). The game is stopped
// then, so the movie clock leaves it out: a script waiting for a frame of a looping movie does not see it jump ahead
// by the held time after the menu closes.
extern "C" long long ff7_game_paused_ms(void) __attribute__((weak));

namespace {
uint64_t game_now() {
    const uint64_t held = ff7_game_paused_ms ? (uint64_t)ff7_game_paused_ms() : 0;
    return movie_stub_clock::default_now() - held;
}
bool g_loop_skipped;   // ffmpeg_loop was called for the skipped movie: it "plays" (looping) until stopped
movie_stub_clock g_clock{game_now};   // the frame number scripts poll (see movie_stub_clock.h), held time left out
bool g_clock_said;
char g_open[512];        // the movie prepared and not yet released (ff7r_movie_open), empty when none
}

// ---- no movie playing: benign

// video/movies.cpp's frame count of the open movie, read by upstream 2.0.13's movie skip (#107,
// tools/ffnx_edit_android.py: ff7_get_movie_frame, "extern uint32_t movie_frames"). No movie is ever opened
// here, so it stays 0, and a skip reads as upstream's fallback for an unknown length (0x7FFF).
uint32_t movie_frames = 0;

void ffmpeg_movie_init() {
    ffnx_warning("FFmpeg is not in this build: movies are skipped\n");
}
void ffmpeg_release_movie_objects() { g_loop_skipped = false; g_clock.stop(); g_open[0] = 0; }   // nothing was ever allocated
void ffmpeg_stop_movie() { g_loop_skipped = false; g_clock.stop(); }

ColorGamutType ntscj_get_overall_color_gamut() {
    static bool said = false;
    if (enable_ntscj_gamut_mode && !said) {
        said = true;
        ffnx_warning("enable_ntscj_gamut_mode: needs the FFmpeg build (its gamut LUTs); using sRGB\n");
    }
    return COLORGAMUT_SRGB;
}

// upstream (video/ntscj.cpp), unchanged: picks the program from the gamut state
void Renderer::setPostprocessingBackend() {
    if (internalState.bIsOverallColorGamut == COLORGAMUT_NTSCJ) backendProgram = RendererProgram::POSTPROCESSING_NTSCJ;
    else backendProgram = RendererProgram::POSTPROCESSING;
}
void Renderer::setYUVMovieBackend() {
    if (internalState.bIsOverallColorGamut == COLORGAMUT_NTSCJ) backendProgram = RendererProgram::YUVMOVIE_TRUECOLOR;
    else backendProgram = RendererProgram::YUVMOVIE;
}

// upstream's sRGB path: no LUT is used outside NTSC-J mode, which this build never enters
void Renderer::AssignGamutLUT() {}
void Renderer::prepareGamutLUTs() {
    if (bgfx::isValid(GLUTHandleNTSCJtoSRGB)) bgfx::destroy(GLUTHandleNTSCJtoSRGB);
    if (bgfx::isValid(GLUTHandleInverseNTSCJtoSRGB)) bgfx::destroy(GLUTHandleInverseNTSCJtoSRGB);
    if (bgfx::isValid(GLUTHandleInverseNTSCJtoSMPTEC)) bgfx::destroy(GLUTHandleInverseNTSCJtoSMPTEC);
    GLUTHandleNTSCJtoSRGB = GLUTHandleInverseNTSCJtoSRGB = GLUTHandleInverseNTSCJtoSMPTEC = BGFX_INVALID_HANDLE;
}

// ---- movie playback: skipped (M2-R16)

uint32_t ffmpeg_prepare_movie(const char *name, bool) {
    std::snprintf(g_open, sizeof g_open, "%s", name);
    std::fprintf(stderr, "[ffnx] movie %s skipped: built without FFmpeg\n", name);
    ffnx_info("movie %s skipped: built without FFmpeg\n", name);
    g_loop_skipped = false;
    if (!g_clock_said) {
        g_clock_said = true;
        ffnx_info("movies are skipped: ffmpeg_get_movie_frame() synthesises frames at 15 fps so scripts waiting on a movie frame finish\n");
    }
    g_clock.start();
    return 0;   // no frames
}
// FF8's (zzz/bink streams); FF8 is not ported
uint32_t ffmpeg_prepare_movie_from_io(const char *name, void *, int (*)(void *, uint8_t *, int),
                                      int64_t (*)(void *, int64_t, int), void (*)(void *), bool with_audio) {
    return ffmpeg_prepare_movie(name, with_audio);
}
// 0: the movie has ended (it has no frames); 1 after ffmpeg_loop (a looping movie goes on)
uint32_t ffmpeg_update_movie_sample(bool) { return g_loop_skipped ? 1 : 0; }
void ffmpeg_loop() { g_loop_skipped = true; g_clock.loop(); }
void ffmpeg_draw_current_frame() {}      // no frame
void draw_yuv_frame(uint32_t) {}
uint32_t ffmpeg_get_movie_frame() { return g_clock.frame(); }   // a clock, not a constant 0 (A.6)
short ffmpeg_get_fps_ratio() { return 1; }   // the game's own 15 FPS timing: nothing to scale
// patches/ffnx nx-0014: the movie open now, as video/movies.cpp says it (from the prepare to the release; a stop leaves it
// open). Nothing is decoded here, but the save-state load and the teardown release it all the same, as with FFmpeg.
const char *ff7r_movie_open() { return g_open[0] ? g_open : nullptr; }
